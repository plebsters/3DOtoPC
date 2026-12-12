// MainWindow.Add.cs - drop discs onto the launcher to add games. Each disc is
// converted in the background by the CLI next to the launcher, one after
// another, into the games folder; the footer shows how far it got, and the
// new game appears when it is done.
//   "3DO to PC CLI" convert <disc> <games folder>\<Title> --name <Title> [--disc <disc 2> ...]
// Discs named "Game (Disc 1 of 2)" bring the others next to them along, as the
// 3DO to PC app does. Discs can be .cue/.iso/.bin/.img/.chd or a .zip/.7z/.rar
// holding one.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading.Tasks;
using System.Windows;

namespace TdoLauncher;

public partial class MainWindow
{
    static readonly string[] DiscExts = { ".cue", ".iso", ".bin", ".img", ".chd", ".zip", ".7z", ".rar" };
    static readonly Regex DiscTag = new(@"\(Disc (\d+) of (\d+)\)", RegexOptions.IgnoreCase);
    readonly Queue<(string first, List<string> extras, string title)> _addQueue = new();
    bool _adding;
    Process? _addProc;

    void Window_DragOver(object sender, DragEventArgs e)
    {
        e.Effects = e.Data.GetDataPresent(DataFormats.FileDrop) && File.Exists(CliPath) ? DragDropEffects.Copy : DragDropEffects.None;
        e.Handled = true;
    }

    void Window_Drop(object sender, DragEventArgs e)
    {
        if (e.Data.GetData(DataFormats.FileDrop) is not string[] paths) return;
        if (!File.Exists(CliPath)) { StatusText.Text = "Adding games needs 3DO to PC CLI.exe next to the launcher."; return; }
        var files = new List<string>();
        foreach (var p in paths)
        {
            if (Directory.Exists(p))
                try { files.AddRange(Directory.EnumerateFiles(p, "*.*", SearchOption.AllDirectories).Where(IsDisc)); } catch { }
            else if (File.Exists(p) && IsDisc(p)) files.Add(p);
        }
        // A .bin/.iso beside a .cue of the same name is that disc; of a multi-part RAR only part 1.
        files = files.Distinct(StringComparer.OrdinalIgnoreCase).ToList();
        files.RemoveAll(f => Regex.Match(f, @"\.part0*(\d+)\.rar$", RegexOptions.IgnoreCase) is { Success: true } m && m.Groups[1].Value != "1");
        files.RemoveAll(f => !f.EndsWith(".cue", StringComparison.OrdinalIgnoreCase) &&
                             files.Exists(c => c.EndsWith(".cue", StringComparison.OrdinalIgnoreCase) &&
                                               string.Equals(Path.ChangeExtension(c, null), Path.ChangeExtension(f, null), StringComparison.OrdinalIgnoreCase)));
        int added = 0;
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var f in files)
        {
            var (first, extras) = DiscSet(f);
            if (!seen.Add(first) || _addQueue.Any(q => string.Equals(q.first, first, StringComparison.OrdinalIgnoreCase))) continue;
            _addQueue.Enqueue((first, extras, GameTitle(first)));
            ++added;
        }
        if (added == 0) { StatusText.Text = "No 3DO discs there (.cue, .iso, .bin, .chd, .zip, .7z, .rar)."; return; }
        if (!_adding) _ = RunAddQueue();
        else StatusText.Text = $"{added} more to add after this one.";
    }

    static bool IsDisc(string f) => DiscExts.Contains(Path.GetExtension(f).ToLowerInvariant());

    /// "Samurai Shodown (1994)(Crystal Dynamics)(EU-US)[!]" -> "Samurai Shodown"
    static string GameTitle(string disc)
    {
        string name = Path.GetFileNameWithoutExtension(disc);
        name = Regex.Replace(name, @"\.part\d+$", "", RegexOptions.IgnoreCase);
        int cut = name.IndexOfAny(new[] { '(', '[' });
        string t = (cut > 0 ? name[..cut] : name).Trim();
        if (t.Length == 0) t = name;
        foreach (char c in Path.GetInvalidFileNameChars()) t = t.Replace(c, '_');
        return t;
    }

    static (string first, List<string> extras) DiscSet(string path)
    {
        string dir = Path.GetDirectoryName(path) ?? ".", file = Path.GetFileName(path);
        var m = DiscTag.Match(file);
        if (!m.Success || !int.TryParse(m.Groups[2].Value, out int count) || count < 2 || count > 15) return (path, new List<string>());
        string Find(int k)
        {
            string stem = Path.GetFileNameWithoutExtension(file[..m.Index] + $"(Disc {k} of {count})" + file[(m.Index + m.Length)..]);
            foreach (string ext in new[] { Path.GetExtension(file) }.Concat(DiscExts))
            {
                string c = Path.Combine(dir, stem + ext);
                if (File.Exists(c)) return c;
            }
            return "";
        }
        string first = Find(1);
        if (first.Length == 0) return (path, new List<string>());
        var extras = new List<string>();
        for (int k = 2; k <= count; ++k) if (Find(k) is { Length: > 0 } d) extras.Add(d);
        return (first, extras);
    }

    async Task RunAddQueue()
    {
        _adding = true;
        int done = 0;
        var failed = new List<string>();
        string? lastFolder = null;
        while (_addQueue.Count > 0)
        {
            var (first, extras, title) = _addQueue.Dequeue();
            string outDir = Path.Combine(_folder, title);
            StatusText.Text = $"Adding {title}…" + (_addQueue.Count > 0 ? $"  ({_addQueue.Count} more waiting)" : "");
            var args = new List<string> { "convert", first, outDir, "--name", title };
            foreach (var x in extras) { args.Add("--disc"); args.Add(x); }
            int code = await Task.Run(() => RunCli(args, Path.Combine(outDir, "add.log"), line =>
                Dispatcher.Invoke(() => StatusText.Text = $"Adding {title}: {Step(line)}")));
            if (code == 0) { ++done; lastFolder = outDir; }
            else failed.Add($"{title} (see add.log in {outDir})");
        }
        _adding = false;
        _addProc = null;
        StatusText.Text = done == 1 ? "1 game added." : done > 1 ? $"{done} games added." : "";
        Rescan(lastFolder);
        if (failed.Count > 0)
            MessageBox.Show(this, "These discs couldn't be converted:\n\n" + string.Join("\n", failed), "Add games",
                            MessageBoxButton.OK, MessageBoxImage.Warning);
    }

    /// What the converter is doing, from a line of its output.
    static string Step(string line)
    {
        if (line.StartsWith("Unpacking", StringComparison.Ordinal)) return "unpacking the disc";
        if (line.StartsWith("Extracted", StringComparison.Ordinal) || line.StartsWith("Volume", StringComparison.Ordinal)) return "reading the disc";
        if (line.Contains("Generated", StringComparison.Ordinal) || line.Contains("source files", StringComparison.Ordinal)) return "translating the game";
        var m = Regex.Match(line, @"\[\s*(\d+)%");
        if (m.Success) return $"compiling ({m.Groups[1].Value}%)";
        if (line.Contains("Build", StringComparison.OrdinalIgnoreCase) || line.Contains("compil", StringComparison.OrdinalIgnoreCase)) return "compiling";
        return "working";
    }

    /// Runs the CLI with args, writing its output to logPath; each line also goes
    /// to onLine. The CLI's exit code.
    int RunCli(List<string> args, string logPath, Action<string>? onLine)
    {
        var output = new StringBuilder();
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(logPath)!);
            var psi = new ProcessStartInfo(CliPath)
            {
                UseShellExecute = false, CreateNoWindow = true,
                RedirectStandardOutput = true, RedirectStandardError = true,
                WorkingDirectory = Path.GetDirectoryName(CliPath)!,
            };
            foreach (var a in args) psi.ArgumentList.Add(a);
            using var p = new Process { StartInfo = psi };
            void Got(string? s) { if (s == null) return; lock (output) output.AppendLine(s); onLine?.Invoke(s); }
            p.OutputDataReceived += (_, e) => Got(e.Data);
            p.ErrorDataReceived += (_, e) => Got(e.Data);
            p.Start();
            _addProc = p;
            p.BeginOutputReadLine(); p.BeginErrorReadLine();
            p.WaitForExit();
            int code = p.ExitCode;
            lock (output) File.WriteAllText(logPath, "\"3DO to PC CLI\" " + string.Join(" ", args.Select(a => a.Contains(' ') ? $"\"{a}\"" : a)) +
                                                      "\n\n" + output + $"\nexit code {code}\n");
            return code;
        }
        catch (Exception ex)
        {
            try { File.WriteAllText(logPath, output + "\n" + ex.Message + "\n"); } catch { }
            return -1;
        }
    }
}
