/* must stay asleep: the bridge relies on the VM being suspended in Sleep() when command callbacks insert their results */
class PyAgent extends AIController {
	function Start()
	{
		while (true) this.Sleep(1000);
	}

	function Save() { return {}; }
	function Load(version, data) {}
}
