// MainWindow.Installer.cs - "Make an installer…": one converted game as a
// Windows Setup program, for putting it on another of your PCs. The CLI next
// to the launcher does the work ("3DO to PC CLI" installer, game_installer.cpp)
// with Inno Setup, a free tool that has to be installed.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading.Tasks;
using System.Windows;

namespace TdoLauncher;

public partial class MainWindow
{
    bool _packing;
    const string InnoPage = "https://jrsoftware.org/isdl.php";

    async void MenuInstaller_Click(object sender, RoutedEventArgs e)
    {
        if (MenuGame(sender) is not { } g) return;
        const string caption = "Make an installer";
        if (_packing) { MessageBox.Show(this, "Another installer is being made. Try again when it's done.", caption); return; }
        if (!File.Exists(CliPath)) { MessageBox.Show(this, $"{Path.GetFileName(CliPath)} is missing from the launcher's folder.", caption); return; }
        if (IsUpdating(g) || string.Equals(_runningFolder, g.Folder, StringComparison.OrdinalIgnoreCase))
        { MessageBox.Show(this, $"{g.Name} is running or being updated. Try again when that's done.", caption); return; }

        // The compatibility list has the proper name ("Dragon's Lair" for the folder Dragon_s_Lair).
        string title = CompatNotes.For(g)?.Game ?? "";
        bool hasSaves = HasFiles(Path.Combine(g.Folder, "nvram")) || HasFiles(Path.Combine(g.Folder, "savestates"));
        string text = $"Make a Windows installer for {(title.Length > 0 ? title : g.Name)}?\n\n" +
                      "It installs the game on any Windows 10 or 11 PC, without 3DO to PC. " +
                      "It holds the files of your disc, so keep it for your own PCs.";
        var saves = MessageBoxResult.No;
        if (hasSaves)
        {
            saves = MessageBox.Show(this, text + "\n\nPut your saved games in it too?", caption, MessageBoxButton.YesNoCancel, MessageBoxImage.Question, MessageBoxResult.No);
            if (saves == MessageBoxResult.Cancel) return;
        }
        else if (MessageBox.Show(this, text, caption, MessageBoxButton.OKCancel, MessageBoxImage.Question) != MessageBoxResult.OK) return;

        string outDir = Path.Combine(Path.GetDirectoryName(Path.TrimEndingDirectorySeparator(_folder)) ?? _folder, "installers");
        var args = new List<string> { "installer", g.Folder, outDir };
        if (title.Length > 0) { args.Add("--title"); args.Add(title); }
        if (saves == MessageBoxResult.Yes) args.Add("--saves");

        _packing = true;
        StatusText.Text = $"Making the installer for {g.Name}… this can take a few minutes.";
        var (code, output) = await Task.Run(() => RunCli(args));
        _packing = false;
        if (code == 0)
        {
            string setup = output.Split('\n').Select(l => l.Trim()).LastOrDefault(l => l.StartsWith("Installer: ", StringComparison.Ordinal))?[11..] ?? "";
            StatusText.Text = $"Installer made: {setup}";
            if (File.Exists(setup))
                Process.Start(new ProcessStartInfo("explorer.exe", $"/select,\"{setup}\"") { UseShellExecute = true });
        }
        else if (code == 2)
        {
            StatusText.Text = "Making installers needs Inno Setup.";
            if (MessageBox.Show(this, "Making installers needs Inno Setup 6, a free tool. Open its download page?\n\n" +
                                      "Install it, then choose Make an installer again.", caption,
                                MessageBoxButton.YesNo, MessageBoxImage.Information) == MessageBoxResult.Yes)
                Process.Start(new ProcessStartInfo(InnoPage) { UseShellExecute = true });
        }
        else
        {
            StatusText.Text = $"The installer for {g.Name} couldn't be made.";
            string tail = string.Join("\n", output.Split('\n').Select(l => l.TrimEnd()).Where(l => l.Length > 0).TakeLast(8));
            MessageBox.Show(this, $"The installer for {g.Name} couldn't be made:\n\n{tail}", caption, MessageBoxButton.OK, MessageBoxImage.Warning);
        }
    }

    static bool HasFiles(string dir)
    {
        try { return Directory.Exists(dir) && Directory.EnumerateFiles(dir).Any(); } catch { return false; }
    }

    /// Runs the CLI without a window: its exit code and everything it printed.
    static (int Code, string Output) RunCli(List<string> args)
    {
        var output = new StringBuilder();
        try
        {
            var psi = new ProcessStartInfo(CliPath)
            {
                UseShellExecute = false, CreateNoWindow = true,
                RedirectStandardOutput = true, RedirectStandardError = true,
                StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8,
                WorkingDirectory = Path.GetDirectoryName(CliPath)!,
            };
            foreach (var a in args) psi.ArgumentList.Add(a);
            using var p = new Process { StartInfo = psi };
            p.OutputDataReceived += (_, e) => { if (e.Data != null) lock (output) output.AppendLine(e.Data); };
            p.ErrorDataReceived += (_, e) => { if (e.Data != null) lock (output) output.AppendLine(e.Data); };
            p.Start();
            p.BeginOutputReadLine(); p.BeginErrorReadLine();
            p.WaitForExit();
            lock (output) return (p.ExitCode, output.ToString());
        }
        catch (Exception ex) { return (-1, ex.Message); }
    }
}
