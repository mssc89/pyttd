/* stub AI for companies controlled from Python through the pyttd bridge. The script itself does nothing; the host calls the Script API in its context */
class PyAgent extends AIInfo {
	function GetAuthor()      { return "pyttd"; }
	function GetName()        { return "PyAgent"; }
	function GetShortName()   { return "PYAG"; }
	function GetDescription() { return "Company controlled from Python (pyttd)."; }
	function GetVersion()     { return 1; }
	function GetDate()        { return "2026-10-14"; }
	function CreateInstance() { return "PyAgent"; }
	function GetAPIVersion()  { return "15"; }
	function UseAsRandomAI()  { return false; }
}

RegisterAI(PyAgent());
