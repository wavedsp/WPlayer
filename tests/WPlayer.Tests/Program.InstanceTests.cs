using System.Diagnostics;
using System.IO;
using WPlayer;

internal static partial class Program
{
    private static int InstanceProbe(string name, string result, string release)
    {
        using var instance = new SingleInstance(name);
        File.WriteAllText(result, instance.IsPrimary.ToString());
        if (!instance.IsPrimary) { instance.ActivateExisting(); return 0; }
        var watch = Stopwatch.StartNew();
        while (!File.Exists(release) && watch.Elapsed.TotalSeconds < 30) Thread.Sleep(20);
        return File.Exists(release) ? 0 : 1;
    }

    private static Process StartProbe(string name, string result, string release)
    {
        var start = new ProcessStartInfo(Environment.ProcessPath!) { UseShellExecute = false, CreateNoWindow = true };
        foreach (string arg in new[] { "--instance-probe", name, result, release }) start.ArgumentList.Add(arg);
        return Process.Start(start) ?? throw new IOException("Could not start the single-instance test process.");
    }

    private static async Task TestSingleInstanceAsync()
    {
        string name = @"Local\WPlayer.Tests." + Guid.NewGuid().ToString("N");
        int activations = 0;
        using (var primary = new SingleInstance(name)) {
            Check(primary.IsPrimary, "First WPlayer owns its single-instance gate");
            primary.Listen(() => Interlocked.Increment(ref activations));
            var children = Enumerable.Range(0, 6).Select(i =>
                StartProbe(name, Path.Combine(root, $"instance-{i}.txt"), Path.Combine(root, "release-unused"))).ToArray();
            try {
                await Task.WhenAll(children.Select(p => p.WaitForExitAsync().WaitAsync(TimeSpan.FromSeconds(15))));
                for (int i = 0; i < children.Length; i++)
                    Check(children[i].ExitCode == 0 && File.ReadAllText(Path.Combine(root, $"instance-{i}.txt")) == "False",
                        "Concurrent additional processes cannot become WPlayer's primary instance");
                await WaitAsync(() => Volatile.Read(ref activations) > 0, 5000);
                Check(activations > 0, "Repeated launches activate the existing instance");
            }
            finally {
                foreach (var child in children) {
                    if (!child.HasExited) child.Kill(true);
                    child.Dispose();
                }
            }
        }
        using (var restarted = new SingleInstance(name))
            Check(restarted.IsPrimary, "Normal shutdown releases the instance gate for relaunch");
        string ready = Path.Combine(root, "abandoned-instance.txt");
        using var owner = StartProbe(name, ready, Path.Combine(root, "never-release"));
        try {
            await WaitAsync(() => File.Exists(ready) && new FileInfo(ready).Length > 0, 10000);
            Check(File.ReadAllText(ready) == "True", "A fresh process acquires the released gate");
            using var secondary = new SingleInstance(name);
            Check(!secondary.IsPrimary, "The test retains an unowned mutex handle across an owner crash");
            owner.Kill(true);
            await owner.WaitForExitAsync();
            using var recovered = new SingleInstance(name);
            Check(recovered.IsPrimary, "WPlayer recovers an abandoned gate after the primary process exits unexpectedly");
        }
        finally { if (!owner.HasExited) owner.Kill(true); }
    }
}
