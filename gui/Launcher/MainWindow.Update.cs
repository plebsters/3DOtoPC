// MainWindow.Update.cs - "Update games": rebuild games that an older 3DO to PC
// converted, so they get the newer runtime's fixes and features without
// converting the disc again. Each game is converted again from its own data
// folder by the CLI next to the launcher (as the README describes by hand):
//   "3DO to PC CLI" convert <game>\data <game> --name N [--disc <game>\data_disc2 ...]
//                   [--hints <game>\interp_hits.txt] [--cover <game>\cover.png]
// A game records the 3DO to PC that built it in game.cfg (converter=); the CLI
// says which it is ("3DO to PC CLI" version).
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
    static readonly string CliPath = Path.Combine(AppContext.BaseDirectory, "3DO to PC CLI.exe");
    string? _buildId;                 // the installed converter's fingerprint; null: unknown
    bool _buildIdAsked;
    bool _updating, _stopUpdating;
    string? _updatingFolder;

    /// The installed converter's fingerprint (asked once). Null without the CLI
    /// (a launcher on its own), which turns Update games off.
    string? BuildId()
    {
        if (_buildIdAsked) return _buildId;
        _buildIdAsked = true;
        if (!File.Exists(CliPath)) return null;
        try
        {
            var psi = new ProcessStartInfo(CliPath) { UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true };
            psi.ArgumentList.Add("version");
            using var p = Process.Start(psi);
            if (p == null) return null;
            string text = p.StandardOutput.ReadToEnd();
            if (!p.WaitForExit(10000)) { try { p.Kill(); } catch { } return null; }
            var m = Regex.Match(text, @"build ([0-9a-f]{16})");
            _buildId = m.Success ? m.Groups[1].Value : null;
        }
        catch { _buildId = null; }
        return _buildId;
    }

    void MarkOutdated()
    {
        string? id = BuildId();
        foreach (var g in _all) g.Outdated = id != null && g.ConverterId != id;
        int n = _all.Count(g => g.Outdated);
        if (_updating) { UpdateButton.Visibility = Visibility.Visible; return; }
        UpdateButton.Content = n == 1 ? "Update 1 game" : $"Update {n} games";
        UpdateButton.Visibility = n > 0 ? Visibility.Visible : Visibility.Collapsed;
    }

    bool IsUpdating(Game g) => _updatingFolder != null && string.Equals(_updatingFolder, g.Folder, StringComparison.OrdinalIgnoreCase);

    /// The bottom button: every game an older version made.
    void UpdateGames_Click(object sender, RoutedEventArgs e)
    {
        if (_updating) { _stopUpdating = true; UpdateButton.Content = "Stopping after this game…"; UpdateButton.IsEnabled = false; return; }
        RunUpdate(_all.Where(g => g.Outdated).OrderBy(g => g.Name, StringComparer.CurrentCultureIgnoreCase).ToList());
    }

    /// The selected games that need updating (the right-click menu).
    List<Game> MenuUpdateTargets() =>
        GameList.SelectedItems.OfType<Game>().Where(g => g.Outdated)
                .OrderBy(g => g.Name, StringComparer.CurrentCultureIgnoreCase).ToList();

    /// Right-click: update this game, or the selected ones.
    void MenuUpdate_Click(object sender, RoutedEventArgs e)
    {
        if (_updating) return;
        RunUpdate(MenuUpdateTargets());
    }

    async void RunUpdate(List<Game> todo)
    {
        if (todo.Count == 0) return;
        string which = todo.Count == 1 ? todo[0].Name : $"{todo.Count} games";
        var answer = MessageBox.Show(this,
            $"{which} {(todo.Count == 1 ? "was" : "were")} made by an older version of 3DO to PC. Rebuild {(todo.Count == 1 ? "it" : "them")} now " +
            "with this version, to get its fixes and features?\n\n" +
            "Each game takes a few minutes. You can keep playing other games meanwhile.\n\n" +
            "The games' own saves are kept. Save states (F5) and places to continue from, saved before the update, " +
            "won't load in the rebuilt games.",
            "Update games", MessageBoxButton.YesNo, MessageBoxImage.Question);
        if (answer != MessageBoxResult.Yes) return;

        _updating = true; _stopUpdating = false;
        UpdateButton.Content = "Stop updating";
        var failed = new List<string>();
        int done = 0;
        for (int i = 0; i < todo.Count && !_stopUpdating; ++i)
        {
            var g = todo[i];
            if (string.Equals(_runningFolder, g.Folder, StringComparison.OrdinalIgnoreCase))
            {
                failed.Add($"{g.Name} (it was running)");
                continue;
            }
            _updatingFolder = g.Folder;
            StatusText.Text = $"Updating {i + 1} of {todo.Count}: {g.Name}…";
            string log = Path.Combine(g.Folder, "update.log");
            int code = await Task.Run(() => RebuildGame(g, log));
            if (code == 0)
            {
                ++done;
                // The old place to continue from can't load in the new build.
                try { if (File.Exists(g.ResumePath)) File.Delete(g.ResumePath); } catch { }
            }
            else failed.Add($"{g.Name} (see update.log in its folder)");
        }
        _updatingFolder = null;
        _updating = false;
        UpdateButton.IsEnabled = true;
        StatusText.Text = done == 1 ? "1 game updated." : $"{done} games updated.";
        if (failed.Count > 0)
            MessageBox.Show(this, "These games weren't updated:\n\n" + string.Join("\n", failed) +
                            "\n\nThey still work as before.", "Update games", MessageBoxButton.OK, MessageBoxImage.Warning);
        Rescan();
    }

    /// Updates one game (the HD textures window: a game an older version made
    /// can't use a pack). True when it worked.
    internal async System.Threading.Tasks.Task<bool> UpdateOne(Game g)
    {
        if (_updating || string.Equals(_runningFolder, g.Folder, StringComparison.OrdinalIgnoreCase)) return false;
        _updating = true; _updatingFolder = g.Folder;
        StatusText.Text = $"Updating {g.Name}…";
        int code = await System.Threading.Tasks.Task.Run(() => RebuildGame(g, Path.Combine(g.Folder, "update.log")));
        if (code == 0) try { if (File.Exists(g.ResumePath)) File.Delete(g.ResumePath); } catch { }
        _updating = false; _updatingFolder = null;
        StatusText.Text = code == 0 ? $"{g.Name} updated." : $"{g.Name} couldn't be updated (see update.log in its folder).";
        Rescan(g.Folder);
        return code == 0;
    }

    internal string? InstalledBuildId() => BuildId();
    internal static string CliExe => CliPath;

    /// Converts one game again from its own folder; the CLI's exit code.
    static int RebuildGame(Game g, string logPath)
    {
        var args = new List<string> { "convert", Path.Combine(g.Folder, "data"), g.Folder, "--name", GameName(g) };
        try
        {
            foreach (var d in Directory.GetDirectories(g.Folder, "data_disc*")
                                       .Where(d => Regex.IsMatch(Path.GetFileName(d), @"^data_disc\d+$"))
                                       .OrderBy(d => int.Parse(Path.GetFileName(d)[9..])))
            { args.Add("--disc"); args.Add(d); }
        }
        catch { }
        string hints = Path.Combine(g.Folder, "interp_hits.txt");
        if (File.Exists(hints)) { args.Add("--hints"); args.Add(hints); }
        if (GameLibrary.FindCoverFile(g.Folder) is { } cover) { args.Add("--cover"); args.Add(cover); }

        var output = new StringBuilder();
        try
        {
            var psi = new ProcessStartInfo(CliPath)
            {
                UseShellExecute = false, CreateNoWindow = true,
                RedirectStandardOutput = true, RedirectStandardError = true,
                WorkingDirectory = Path.GetDirectoryName(CliPath)!,
            };
            foreach (var a in args) psi.ArgumentList.Add(a);
            using var p = new Process { StartInfo = psi };
            p.OutputDataReceived += (_, e) => { if (e.Data != null) lock (output) output.AppendLine(e.Data); };
            p.ErrorDataReceived += (_, e) => { if (e.Data != null) lock (output) output.AppendLine(e.Data); };
            p.Start();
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

    /// The name the game was converted with: game.cfg's name= (games from
    /// December 2026 on), else the one built into it (src\recomp_table.cpp),
    /// else its .exe's name.
    static string GameName(Game g)
    {
        if (!string.IsNullOrWhiteSpace(g.ConvertedName)) return g.ConvertedName!;
        try
        {
            string table = Path.Combine(g.Folder, "src", "recomp_table.cpp");
            if (File.Exists(table))
                foreach (string line in File.ReadLines(table))
                {
                    var m = Regex.Match(line, "tdort_game_name\\[\\] = \"((?:[^\"\\\\]|\\\\.)*)\"");
                    if (m.Success) return Regex.Unescape(m.Groups[1].Value);
                }
        }
        catch { }
        return Path.GetFileNameWithoutExtension(g.ExePath);
    }
}
