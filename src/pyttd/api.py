"""the AI Script API, mirroring the AI* classes of Squirrel AIs

use it through an agent: `agent.api.AIRoad.BuildRoad(a, b)` acts for that agent, and behaves as in Squirrel. This module holds the classes themselves (for isinstance checks and type hints); calling them directly acts for whichever agent was used last

differences from Squirrel, all forced by the language:
- AIList and its subclasses are Python objects. Valuate() takes any Python callable; list constructors take no filter function (use Valuate/Keep* instead)
- AITestMode, AIExecMode and AIAccounting are context managers:
      with api.AITestMode():
          ok = api.AIRoad.BuildRoad(a, b)   # estimate only
- text arguments (company names, signs, ...) are plain strings
- commands wait for the agent's command slot (see Agent.auto_wait) instead of the script being suspended
"""

from __future__ import annotations

import heapq
import itertools
from typing import TYPE_CHECKING, Any, Callable, Iterator

from ._engine import _openttd

if TYPE_CHECKING:
    from .game import Agent

_c = None  # the engine's generated API module, once _init() ran


class AIList:
    """a set of items with an integer value each, kept in a chosen sort order"""

    SORT_BY_VALUE = 0
    SORT_BY_ITEM = 1
    SORT_ASCENDING = True
    SORT_DESCENDING = False

    def __init__(self):
        self._values: dict[int, int] = {}
        self._sorter = AIList.SORT_BY_VALUE
        self._ascending = False
        self._iter: list[int] = []
        self._pos = 0

    @classmethod
    def _from_pairs(cls, pairs, lst: AIList | None = None) -> AIList:
        lst = cls.__new__(cls) if lst is None else lst
        AIList.__init__(lst)
        lst._values = dict(pairs)
        return lst

    def _order(self) -> list[int]:
        if self._sorter == AIList.SORT_BY_VALUE:
            keys = sorted(self._values, key=lambda i: (self._values[i], i))
        else:
            keys = sorted(self._values)
        if not self._ascending:
            keys.reverse()
        return keys

    # Python protocol
    def __len__(self) -> int:
        return len(self._values)

    def __contains__(self, item: int) -> bool:
        return item in self._values

    def __iter__(self) -> Iterator[int]:
        return iter(self._order())

    def __getitem__(self, item: int) -> int:
        return self._values[item]

    def __setitem__(self, item: int, value: int | bool | None) -> None:
        if value is None:
            self.RemoveItem(item)
        elif item in self._values:
            self.SetValue(item, value)
        else:
            self.AddItem(item, value)

    def __repr__(self) -> str:
        return f"{type(self).__name__}({dict((i, self._values[i]) for i in self._order())})"

    def items(self) -> list[tuple[int, int]]:
        """(item, value) pairs in sort order, like Squirrel's `foreach (item, value in list)`"""
        return [(i, self._values[i]) for i in self._order()]

    # Squirrel API
    def AddItem(self, item: int, value: int = 0) -> None:
        self._values.setdefault(int(item), int(value))

    def RemoveItem(self, item: int) -> None:
        self._values.pop(item, None)

    def Clear(self) -> None:
        self._values.clear()

    def HasItem(self, item: int) -> bool:
        return item in self._values

    def Begin(self) -> int:
        self._iter, self._pos = self._order(), 0
        return self.Next()

    def Next(self) -> int:
        self._pos += 1
        return self._iter[self._pos - 1] if self._pos <= len(self._iter) else 0

    def IsEnd(self) -> bool:
        return self._pos > len(self._iter)

    def IsEmpty(self) -> bool:
        return not self._values

    def Count(self) -> int:
        return len(self._values)

    def GetValue(self, item: int) -> int:
        return self._values.get(item, 0)

    def SetValue(self, item: int, value: int) -> bool:
        if item not in self._values:
            return False
        self._values[item] = int(value)
        return True

    def Sort(self, sorter: int, ascending: bool) -> None:
        self._sorter, self._ascending = sorter, bool(ascending)

    def AddList(self, other: AIList) -> None:
        if other is not self:
            self._values.update(other._values)

    def SwapList(self, other: AIList) -> None:
        self.__dict__, other.__dict__ = other.__dict__, self.__dict__

    def _remove_if(self, pred: Callable[[int, int], bool]) -> None:
        self._values = {i: v for i, v in self._values.items() if not pred(i, v)}

    def RemoveAboveValue(self, value: int) -> None:
        self._remove_if(lambda i, v: v > value)

    def RemoveBelowValue(self, value: int) -> None:
        self._remove_if(lambda i, v: v < value)

    def RemoveBetweenValue(self, start: int, end: int) -> None:
        self._remove_if(lambda i, v: start < v < end)

    def RemoveValue(self, value: int) -> None:
        self._remove_if(lambda i, v: v == value)

    def RemoveTop(self, count: int) -> None:
        for item in self._order()[: max(count, 0)]:
            del self._values[item]

    def RemoveBottom(self, count: int) -> None:
        if count > 0:
            for item in self._order()[-count:]:
                del self._values[item]

    def RemoveList(self, other: AIList) -> None:
        self._remove_if(lambda i, v: i in other._values)

    def KeepAboveValue(self, value: int) -> None:
        self._remove_if(lambda i, v: v <= value)

    def KeepBelowValue(self, value: int) -> None:
        self._remove_if(lambda i, v: v >= value)

    def KeepBetweenValue(self, start: int, end: int) -> None:
        self._remove_if(lambda i, v: v <= start or v >= end)

    def KeepValue(self, value: int) -> None:
        self._remove_if(lambda i, v: v != value)

    def KeepTop(self, count: int) -> None:
        self.RemoveBottom(self.Count() - count)

    def KeepBottom(self, count: int) -> None:
        self.RemoveTop(self.Count() - count)

    def KeepList(self, other: AIList) -> None:
        self._remove_if(lambda i, v: i not in other._values)

    def Valuate(self, valuator: Callable[..., int | bool], *args) -> None:
        """set each item's value to valuator(item, *args). Like in Squirrel, it may not issue commands"""
        _openttd.no_commands_begin()
        try:
            values = {}
            for item in self._values:
                v = valuator(item, *args)
                if not isinstance(v, (int, bool)):
                    raise TypeError(f"valuator returned {type(v).__name__}, expected int or bool")
                values[item] = int(v)
            self._values = values
        finally:
            _openttd.no_commands_end()


class AITileList(AIList):
    """a list of tiles, with rectangle helpers"""

    def _rect(self, tile_from: int, tile_to: int) -> Iterator[int]:
        Map = _c.AIMap
        if not (Map.IsValidTile(tile_from) and Map.IsValidTile(tile_to)):
            return
        x0, x1 = sorted((Map.GetTileX(tile_from), Map.GetTileX(tile_to)))
        y0, y1 = sorted((Map.GetTileY(tile_from), Map.GetTileY(tile_to)))
        for y in range(y0, y1 + 1):
            for x in range(x0, x1 + 1):
                yield Map.GetTileIndex(x, y)

    def AddRectangle(self, tile_from: int, tile_to: int) -> None:
        for tile in self._rect(tile_from, tile_to):
            self.AddItem(tile)

    def AddTile(self, tile: int) -> None:
        if _c.AIMap.IsValidTile(tile):
            self.AddItem(tile)

    def RemoveRectangle(self, tile_from: int, tile_to: int) -> None:
        for tile in self._rect(tile_from, tile_to):
            self.RemoveItem(tile)

    def RemoveTile(self, tile: int) -> None:
        if _c.AIMap.IsValidTile(tile):
            self.RemoveItem(tile)


class AIPriorityQueue:
    """items (any Python value) popped in order of lowest priority first"""

    def __init__(self):
        self._heap: list = []
        self._count = itertools.count()

    def Insert(self, item, priority: int) -> bool:
        heapq.heappush(self._heap, (priority, next(self._count), item))
        return True

    def Pop(self):
        return heapq.heappop(self._heap)[2] if self._heap else None

    def Peek(self):
        return self._heap[0][2] if self._heap else None

    def Exists(self, item) -> bool:
        return any(e[2] == item for e in self._heap)

    def Clear(self) -> None:
        self._heap.clear()

    def IsEmpty(self) -> bool:
        return not self._heap

    def Count(self) -> int:
        return len(self._heap)


def _make_list_class(name: str, classes: dict[str, type]) -> type:
    if name in classes:
        return classes[name]
    spec = getattr(_c._lists, name)
    base = _make_list_class(spec.base, classes) if spec.base != "AIList" else AIList
    attrs = {k: getattr(spec, k) for k in dir(spec) if k.isupper()}
    fill = getattr(spec, "fill", None)

    def __init__(self, *args):
        if fill is None:
            raise TypeError(f"{name} cannot be constructed")
        AIList._from_pairs(fill(*args), self)

    attrs["__init__"] = __init__
    attrs["__doc__"] = f"Squirrel {name}; constructor arguments as in the AI API docs."
    if name == "AITileList":
        cls = AITileList
        for k, v in attrs.items():
            setattr(cls, k, v)
    else:
        cls = type(name, (base,), attrs)
    classes[name] = cls
    return cls


def _wrap_list_result(fn):
    def wrapper(*args):
        return AIList._from_pairs(fn(*args))

    wrapper.__name__ = fn.__name__
    wrapper.__doc__ = fn.__doc__
    return staticmethod(wrapper)


def _make_convert(cls):
    return staticmethod(lambda event: event if isinstance(event, cls) else None)


def _init() -> None:
    """fill this module with the engine's AI* classes (loading the engine if needed)"""
    global _c
    if _c is not None:
        return
    c = _openttd.api
    names = {}
    for name in dir(c):
        if name.startswith("AI"):
            names[name] = getattr(c, name)
    for name, cls in names.items():
        if name.startswith("AIEvent") and isinstance(cls, type) and issubclass(cls, c.AIEvent):
            cls.Convert = _make_convert(cls)
    for scope, fname in c._list_returning:
        setattr(scope, fname, _wrap_list_result(getattr(scope, fname)))
    _c = c
    list_classes: dict[str, type] = {}
    for name in dir(c._lists):
        if name.startswith("AI"):
            names[name] = _make_list_class(name, list_classes)
    # the Python classes defined here (AIList, the scopes, ...) win over the engine's
    for name, value in names.items():
        if name not in _PYTHON_CLASSES:
            globals()[name] = value


def __getattr__(name: str) -> Any:
    if name.startswith("AI") and _c is None:
        _init()
        if name in globals():
            return globals()[name]
    raise AttributeError(f"module {__name__!r} has no attribute {name!r}")


class _Scope:
    """a Script API scope object, open for one agent while inside the with block"""

    _kind: str  # name of the engine's scope constant

    def __init__(self, company: int | None = None):
        self._company = company

    def _kind_value(self) -> int:
        return getattr(_openttd, self._kind)

    def _select(self) -> None:
        if self._company is not None:
            _openttd.set_agent(self._company)

    def __enter__(self):
        self._select()
        self._index = _openttd.push_scope(self._kind_value())
        return self

    def __exit__(self, *exc) -> None:
        self._select()
        _openttd.pop_scope(self._index)


class AITestMode(_Scope):
    """commands inside only check whether they would succeed and what they would cost"""

    _kind = "SCOPE_TEST_MODE"


class AIExecMode(_Scope):
    """commands inside are executed (the default), e.g. to escape an outer AITestMode"""

    _kind = "SCOPE_EXEC_MODE"


class AIAccounting(_Scope):
    """sums the costs of commands issued inside, including test-mode estimates"""

    _kind = "SCOPE_ACCOUNTING"

    def GetCosts(self) -> int:
        self._select()
        return _openttd.accounting_get_costs(self._index)

    def ResetCosts(self) -> None:
        self._select()
        _openttd.accounting_reset_costs(self._index)


_PYTHON_CLASSES = {"AIList", "AITileList", "AIPriorityQueue", "AITestMode", "AIExecMode", "AIAccounting"}


# --- The API bound to one agent ---


def _bind(agent: Agent, fn: Callable) -> Callable:
    """fn acting for agent; a command refused while the agent is suspended is retried once it may act"""
    company = agent.company

    def call(*args):
        _openttd.set_agent(company)
        try:
            return fn(*args)
        except BlockingIOError:
            if not agent.auto_wait:
                raise
        # refused before anything was executed, so issuing it again is safe
        agent.wait_ready()
        _openttd.set_agent(company)
        return fn(*args)

    call.__name__ = getattr(fn, "__name__", "call")
    call.__doc__ = getattr(fn, "__doc__", None)
    return call


class _BoundClass:
    """an AI* class whose functions act for one agent; constants pass through"""

    def __init__(self, agent: Agent, cls: type):
        self._agent = agent
        self._cls = cls

    def __getattr__(self, name: str) -> Any:
        attr = getattr(self._cls, name)
        if callable(attr) and not isinstance(attr, type):
            attr = _bind(self._agent, attr)
        setattr(self, name, attr)
        return attr

    def __call__(self, *args):
        """construct the class (a list or scope object) for this agent"""
        _openttd.set_agent(self._agent.company)
        if issubclass(self._cls, _Scope):
            return self._cls(self._agent.company)
        return self._cls(*args)

    def __instancecheck__(self, obj: Any) -> bool:
        return isinstance(obj, self._cls)

    def __repr__(self) -> str:
        return f"<{self._cls.__name__} for company {self._agent.company}>"


class AgentAPI:
    """the Script API acting for one agent: `agent.api.AIRoad.BuildRoad(a, b)`

    attribute names are those of the AI API docs; see the module docstring for the differences from Squirrel. isinstance checks use the classes in `pyttd.api`
    """

    def __init__(self, agent: Agent):
        self._agent = agent

    def __getattr__(self, name: str) -> Any:
        if not name.startswith("AI"):
            raise AttributeError(name)
        _init()
        cls = globals().get(name)
        if cls is None:
            raise AttributeError(f"the AI API has no {name}")
        bound = cls if cls is AIPriorityQueue else _BoundClass(self._agent, cls)
        setattr(self, name, bound)
        return bound

    def __dir__(self) -> list[str]:
        _init()
        return sorted(n for n in globals() if n.startswith("AI"))
