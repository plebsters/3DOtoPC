using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Text;
using System.Text.RegularExpressions;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using Microsoft.Win32;

namespace TdoConverter;

/// The Compare tab: record a play-through of a converted game (the runtime
/// writes every button press with its frame, TDORT_RECORD_INPUT), then replay
/// it on 3DO to PC and on the console (the Opera emulator, with the user's
/// BIOS) and make a side-by-side video with tools\reference\compare.py.
public partial class MainWindow
{
    private Process? _cmpProc;          // compare.py, or the game being recorded
    private bool _cmpBusy, _cmpCancelled;
    private string? _cmpVideo;          // the last video made
    private string? _cmpNote;           // compare.py's "note:" (where the two games stopped matching)
    private string? _cmpExtraRecording; // a button file picked with "Use a button file…"

    private sealed class RecordingItem
    {
        public string Path = "";
        public string Label = "";
        public override string ToString() => Label;
    }

    // ------------------------------------------------------------ folders

    /// tools\reference next to the app (dist\ and the installer carry it), or in
    /// the source tree when the app runs from a build folder.
    private static string? ReferenceDir()
    {
        string? dir = AppContext.BaseDirectory;
        for (int i = 0; i < 7 && dir is not null; ++i)
        {
            string candidate = System.IO.Path.Combine(dir, "tools", "reference");
            if (File.Exists(System.IO.Path.Combine(candidate, "compare.py"))) return candidate;
            dir = System.IO.Path.GetDirectoryName(dir.TrimEnd(System.IO.Path.DirectorySeparatorChar));
        }
        return null;
    }

    /// "comparisons" beside the games folder: videos in comparisons\<game>\,
    /// recordings in comparisons\recordings\<game>\.
    private static string ComparisonsDir()
    {
        string root = System.IO.Path.GetDirectoryName(GamesFolder()) ?? AppContext.BaseDirectory;
        string dir = System.IO.Path.Combine(root, "comparisons");
        try { Directory.CreateDirectory(dir); } catch { }
        return dir;
    }

    private string? CmpGame => string.IsNullOrWhiteSpace(CmpGameBox.Text) ? null : CmpGameBox.Text;
    private string? CmpDisc => string.IsNullOrWhiteSpace(CmpDiscBox.Text) ? null : CmpDiscBox.Text;

    private string CmpGameName()
    {
        if (CmpGame is null) return "game";
        string folder = System.IO.Path.GetFileName(System.IO.Path.GetDirectoryName(CmpGame) ?? "") ?? "";
        if (string.IsNullOrEmpty(folder)) folder = System.IO.Path.GetFileNameWithoutExtension(CmpGame);
        return folder;
    }

    private string RecordingsDir()
    {
        string dir = System.IO.Path.Combine(ComparisonsDir(), "recordings", CmpGameName());
        try { Directory.CreateDirectory(dir); } catch { }
        return dir;
    }

    // ------------------------------------------------------------ setup

    private static string? FindOnPath(params string[] names)
    {
        string path = Environment.GetEnvironmentVariable("PATH") ?? "";
        foreach (string d in path.Split(System.IO.Path.PathSeparator))
        {
            if (string.IsNullOrWhiteSpace(d)) continue;
            foreach (string n in names)
            {
                try
                {
                    string f = System.IO.Path.Combine(d.Trim('"'), n);
                    if (File.Exists(f)) return f;
                }
                catch { }
            }
        }
        return null;
    }

    /// What the console side still needs, or an empty list when it is ready.
    private List<string> CmpMissing()
    {
        var missing = new List<string>();
        string? refDir = ReferenceDir();
        if (refDir is null) { missing.Add("the comparison tools (tools\\reference)"); return missing; }
        if (FindOnPath("py.exe", "python.exe", "python3", "python") is null) missing.Add("Python");
        if (FindOnPath("ffmpeg.exe", "ffmpeg") is null) missing.Add("ffmpeg");
        if (!File.Exists(System.IO.Path.Combine(refDir, "core", "opera_libretro.dll"))
            && !File.Exists(System.IO.Path.Combine(refDir, "core", "opera_libretro.so"))) missing.Add("the Opera emulator core");
        if (!File.Exists(System.IO.Path.Combine(refDir, "ref_runner.exe"))
            && !File.Exists(System.IO.Path.Combine(refDir, "ref_runner"))) missing.Add("ref_runner");
        if (!File.Exists(System.IO.Path.Combine(refDir, "bios", "panafz1.bin"))) missing.Add("your BIOS (panafz1.bin)");
        return missing;
    }

    private void CmpRefreshSetup()
    {
        var missing = CmpMissing();
        if (missing.Count == 0)
        {
            CmpSetupText.Text = "Ready: Python, ffmpeg, the Opera core and your BIOS were found.";
            CmpSetupText.Foreground = GoodBrush;
        }
        else
        {
            CmpSetupText.Text = "Needs " + string.Join(", ", missing) + ". Set up installs everything but the BIOS.";
            CmpSetupText.Foreground = BadBrush;
        }
        CmpBiosButton.Visibility = missing.Any(m => m.Contains("BIOS")) ? Visibility.Visible : Visibility.Collapsed;
    }

    private void CmpShown()
    {
        CmpRefreshSetup();
        CmpUpdateButtons();
    }

    // The "3DO to PC on its own" layouts: no console side, so no disc, BIOS,
    // Opera core or ref_runner is needed, only Python and ffmpeg.
    private bool CmpPcOnly => CmpLayoutPc1x?.IsChecked == true || CmpLayoutPc4x?.IsChecked == true || CmpLayoutPcBoth?.IsChecked == true;

    private void CmpLayout_Checked(object sender, RoutedEventArgs e)
    {
        if (IsLoaded) CmpUpdateButtons();
    }

    private void CmpUpdateButtons()
    {
        bool ready = !_cmpBusy && CmpGame is not null;
        CmpRecordButton.IsEnabled = ready;
        CmpVideoButton.IsEnabled = ready && (CmpDisc is not null || CmpPcOnly);
        CmpCancelButton.IsEnabled = _cmpBusy;
        CmpSetupButton.IsEnabled = !_cmpBusy;
        CmpOpenVideoButton.IsEnabled = !_cmpBusy && _cmpVideo is not null && File.Exists(_cmpVideo);
    }

    private async void CmpSetup_Click(object sender, RoutedEventArgs e)
    {
        string? refDir = ReferenceDir();
        if (refDir is null)
        {
            MessageBox.Show(this, "The comparison tools (tools\\reference) were not found next to 3DO to PC.", "3DO to PC");
            return;
        }
        // In its own window: it may install Python and ffmpeg with winget and
        // shows what it does.
        var psi = new ProcessStartInfo("powershell.exe",
            $"-NoProfile -ExecutionPolicy Bypass -NoExit -File \"{System.IO.Path.Combine(refDir, "Setup-Reference.ps1")}\"")
        { UseShellExecute = true, WorkingDirectory = refDir };
        _cmpBusy = true; CmpUpdateButtons();
        CmpStatus.Text = "Setting up the console side (close its window when it says it finished)…";
        try
        {
            using var p = Process.Start(psi);
            if (p is not null) await p.WaitForExitAsync();
        }
        catch (Exception ex) { CmpLog.AppendText("Setup could not start: " + ex.Message + "\n"); }
        _cmpBusy = false;
        // A fresh PATH: the setup may have just installed Python or ffmpeg.
        string user = Environment.GetEnvironmentVariable("PATH", EnvironmentVariableTarget.User) ?? "";
        string machine = Environment.GetEnvironmentVariable("PATH", EnvironmentVariableTarget.Machine) ?? "";
        Environment.SetEnvironmentVariable("PATH", machine + ";" + user);
        CmpStatus.Text = "Setup finished.";
        CmpShown();
    }

    private void CmpBios_Click(object sender, RoutedEventArgs e)
    {
        string? refDir = ReferenceDir();
        if (refDir is null) return;
        var dlg = new OpenFileDialog
        {
            Title = "Choose your console's BIOS (Panasonic FZ-1)",
            Filter = "BIOS files (*.bin;*.rom)|*.bin;*.rom|All files|*.*",
        };
        if (dlg.ShowDialog(this) != true) return;
        try
        {
            var size = new FileInfo(dlg.FileName).Length;
            if (size != 1024 * 1024 &&
                MessageBox.Show(this, $"That file is {size:N0} bytes; the FZ-1 BIOS is 1,048,576. Use it anyway?", "3DO to PC",
                                MessageBoxButton.YesNo) != MessageBoxResult.Yes) return;
            string dir = System.IO.Path.Combine(refDir, "bios");
            Directory.CreateDirectory(dir);
            File.Copy(dlg.FileName, System.IO.Path.Combine(dir, "panafz1.bin"), true);
        }
        catch (Exception ex) { MessageBox.Show(this, "Could not copy the BIOS: " + ex.Message, "3DO to PC"); }
        CmpRefreshSetup();
    }

    // ------------------------------------------------------------ game and disc

    private void CmpBrowseGame_Click(object sender, RoutedEventArgs e)
    {
        var dlg = new OpenFileDialog
        {
            Title = "Choose a converted game",
            Filter = "Converted game (*.exe)|*.exe",
            InitialDirectory = GamesFolder(),
        };
        if (dlg.ShowDialog(this) == true) CmpSetGame(dlg.FileName);
    }

    private void CmpBrowseDisc_Click(object sender, RoutedEventArgs e)
    {
        var dlg = new OpenFileDialog
        {
            Title = "Choose the game's disc image",
            Filter = "3DO disc images (*.cue;*.iso;*.chd;*.bin;*.zip;*.7z;*.rar)|*.cue;*.iso;*.chd;*.bin;*.zip;*.7z;*.rar|All files|*.*",
        };
        if (CmpDisc is not null) dlg.InitialDirectory = System.IO.Path.GetDirectoryName(CmpDisc);
        if (dlg.ShowDialog(this) == true) { CmpDiscBox.Text = dlg.FileName; CmpUpdateButtons(); }
    }

    private void CmpSetGame(string exe)
    {
        CmpGameBox.Text = exe;
        _cmpExtraRecording = null;
        // The disc it was converted from: game.cfg's "disc=" line (games
        // converted from now on), if that file is still there.
        string cfg = System.IO.Path.Combine(System.IO.Path.GetDirectoryName(exe) ?? "", "game.cfg");
        string? disc = null;
        try
        {
            if (File.Exists(cfg))
                foreach (string line in File.ReadAllLines(cfg))
                    if (line.StartsWith("disc=", StringComparison.Ordinal)) disc = line.Substring(5).Trim();
        }
        catch { }
        if (disc is not null && File.Exists(disc)) CmpDiscBox.Text = disc;
        else if (CmpDisc is not null && !string.Equals(CmpGameName(), GameFolderName(CmpDisc), StringComparison.OrdinalIgnoreCase))
            CmpDiscBox.Text = "";
        CmpStatus.Text = CmpDisc is null ? "Choose the game's disc too." : "Record a play-through, or make the video without buttons.";
        CmpLoadRecordings(null);
        CmpUpdateButtons();
    }

    private void CmpDrop(string[] paths)
    {
        if (_cmpBusy) return;
        foreach (string p in paths)
        {
            string ext = System.IO.Path.GetExtension(p).ToLowerInvariant();
            if (ext == ".exe") CmpSetGame(p);
            else if (ext is ".cue" or ".iso" or ".chd" or ".bin" or ".zip" or ".7z" or ".rar") { CmpDiscBox.Text = p; CmpUpdateButtons(); }
            else if (ext == ".txt") { _cmpExtraRecording = p; CmpLoadRecordings(p); }
        }
    }

    // ------------------------------------------------------------ recordings

    private static (int presses, int lastFrame) RecordingStats(string file)
    {
        int presses = 0, last = 0;
        try
        {
            foreach (string raw in File.ReadLines(file))
            {
                string line = raw;
                int hash = line.IndexOf('#');
                if (hash >= 0)
                {
                    var m = Regex.Match(line, @"at frame (\d+)");
                    if (m.Success) last = Math.Max(last, int.Parse(m.Groups[1].Value, CultureInfo.InvariantCulture));
                    line = line.Substring(0, hash);
                }
                foreach (Match m in Regex.Matches(line, @"(\d+)(?:-(\d+))?:"))
                {
                    ++presses;
                    int end = int.Parse(m.Groups[m.Groups[2].Success ? 2 : 1].Value, CultureInfo.InvariantCulture);
                    last = Math.Max(last, end);
                }
            }
        }
        catch { }
        return (presses, last);
    }

    private void CmpLoadRecordings(string? select)
    {
        CmpRecordingList.Items.Clear();
        CmpRecordingList.Items.Add(new RecordingItem { Path = "", Label = "No buttons (intros and attract mode only)" });
        var files = new List<string>();
        if (CmpGame is not null)
        {
            try { files.AddRange(Directory.GetFiles(RecordingsDir(), "*.txt").OrderByDescending(File.GetLastWriteTime)); }
            catch { }
        }
        if (_cmpExtraRecording is not null && !files.Contains(_cmpExtraRecording)) files.Insert(0, _cmpExtraRecording);
        RecordingItem? chosen = null;
        foreach (string f in files)
        {
            var (presses, last) = RecordingStats(f);
            var item = new RecordingItem
            {
                Path = f,
                Label = $"{System.IO.Path.GetFileNameWithoutExtension(f)}   ({last / 60.0:0} s, {presses} presses)",
            };
            CmpRecordingList.Items.Add(item);
            if (select is not null && string.Equals(f, select, StringComparison.OrdinalIgnoreCase)) chosen = item;
        }
        CmpRecordingList.SelectedItem = chosen ?? (CmpRecordingList.Items.Count > 1 ? CmpRecordingList.Items[1] : CmpRecordingList.Items[0]);
    }

    private string? CmpSelectedRecording =>
        CmpRecordingList.SelectedItem is RecordingItem r && r.Path.Length > 0 ? r.Path : null;

    private void CmpRecording_Changed(object sender, SelectionChangedEventArgs e)
    {
        string? f = CmpSelectedRecording;
        if (f is null) { CmpRecordingInfo.Text = "The video shows the start of the game with nobody pressing anything."; return; }
        var (presses, last) = RecordingStats(f);
        CmpRecordingInfo.Text = $"{presses} presses over {last / 60.0:0.0} seconds ({last} frames).";
    }

    private void CmpOpenRecording_Click(object sender, RoutedEventArgs e)
    {
        var dlg = new OpenFileDialog
        {
            Title = "Choose a button file (a recording, or one written by hand)",
            Filter = "Button files (*.txt)|*.txt",
            InitialDirectory = ReferenceDir() is { } r ? System.IO.Path.Combine(r, "presses") : ComparisonsDir(),
        };
        if (dlg.ShowDialog(this) != true) return;
        _cmpExtraRecording = dlg.FileName;
        CmpLoadRecordings(dlg.FileName);
    }

    private void CmpShowRecording_Click(object sender, RoutedEventArgs e)
    {
        string? f = CmpSelectedRecording;
        if (f is not null && File.Exists(f)) Process.Start("explorer.exe", $"/select,\"{f}\"");
        else if (CmpGame is not null) OpenFolder(RecordingsDir());
    }

    /// Plays the game in its window with TDORT_RECORD_INPUT on. The game starts
    /// with no saves, as the replays do (they run with the saves moved aside),
    /// so what it does with the presses is the same each time.
    private async void CmpRecord_Click(object sender, RoutedEventArgs e)
    {
        if (CmpGame is null || _cmpBusy) return;
        string exe = CmpGame;
        string gameDir = System.IO.Path.GetDirectoryName(exe) ?? ".";
        string file = System.IO.Path.Combine(RecordingsDir(), DateTime.Now.ToString("yyyy-MM-dd HH.mm.ss", CultureInfo.InvariantCulture) + ".txt");
        string nvram = System.IO.Path.Combine(gameDir, "nvram");
        string aside = nvram + ".before-recording";
        bool moved = false;
        try
        {
            if (Directory.Exists(nvram) && !Directory.Exists(aside)) { Directory.Move(nvram, aside); moved = true; }
        }
        catch (Exception ex) { CmpLog.AppendText("Could not move the saves aside: " + ex.Message + "\n"); }

        _cmpBusy = true; CmpUpdateButtons();
        CmpStatus.Text = "Recording: play, then close the game's window.";
        CmpProgress.IsIndeterminate = true;
        CmpLog.AppendText($"Recording {CmpGameName()} to {file}\n");
        try
        {
            var psi = new ProcessStartInfo(exe) { UseShellExecute = false, WorkingDirectory = gameDir };
            psi.Environment["TDORT_RECORD_INPUT"] = file;
            using var p = Process.Start(psi);
            _cmpProc = p;
            if (p is not null) await p.WaitForExitAsync();
        }
        catch (Exception ex) { CmpLog.AppendText("The game did not start: " + ex.Message + "\n"); }
        _cmpProc = null;
        try
        {
            // Back as they were: the play-through's own saves go.
            if (moved)
            {
                if (Directory.Exists(nvram)) Directory.Delete(nvram, true);
                Directory.Move(aside, nvram);
            }
        }
        catch (Exception ex) { CmpLog.AppendText("Could not put the saves back (they are in " + aside + "): " + ex.Message + "\n"); }
        CmpProgress.IsIndeterminate = false;
        _cmpBusy = false;
        if (File.Exists(file))
        {
            var (presses, last) = RecordingStats(file);
            if (presses == 0)
            {
                CmpStatus.Text = "No buttons were pressed; nothing kept.";
                try { File.Delete(file); } catch { }
            }
            else
            {
                CmpStatus.Text = $"Recorded {presses} presses over {last / 60.0:0} seconds.";
                CmpLog.AppendText(CmpStatus.Text + "\n");
            }
            CmpLoadRecordings(presses > 0 ? file : null);
        }
        else
        {
            CmpStatus.Text = "Nothing was recorded. Convert the game again with this version of 3DO to PC.";
            CmpLog.AppendText(CmpStatus.Text + "\n");
        }
        CmpUpdateButtons();
    }

    // ------------------------------------------------------------ the video

    private static (string exe, string prefix)? PythonCommand()
    {
        if (FindOnPath("py.exe") is { } py) return (py, "-3 ");
        if (FindOnPath("python.exe", "python3", "python") is { } python) return (python, "");
        return null;
    }

    private static string Q(string s) => "\"" + s.Replace("\"", "\\\"") + "\"";

    private async void CmpVideo_Click(object sender, RoutedEventArgs e)
    {
        bool pcOnly = CmpPcOnly;
        if (_cmpBusy || CmpGame is null || (CmpDisc is null && !pcOnly)) return;
        string? refDir = ReferenceDir();
        var missing = CmpMissing();
        if (pcOnly) missing.RemoveAll(m => !(m == "Python" || m == "ffmpeg" || m.StartsWith("the comparison tools")));
        if (refDir is null || missing.Count > 0)
        {
            MessageBox.Show(this, (pcOnly ? "The video needs " : "The console side needs ") + string.Join(", ", missing) +
                                  (pcOnly ? ".\n\nClick Set up…, then try again." : ".\n\nClick Set up… (and Choose BIOS… for the BIOS), then try again."), "3DO to PC");
            return;
        }
        var python = PythonCommand();
        if (python is null) return;

        string title = CmpGameName().Replace('_', ' ').Trim();
        string outDir = System.IO.Path.Combine(ComparisonsDir(), string.Concat(title.Split(System.IO.Path.GetInvalidFileNameChars())));
        string layout = CmpLayout1x.IsChecked == true ? "1x" : CmpLayout4x.IsChecked == true ? "4x"
                      : CmpLayoutPc1x.IsChecked == true ? "pc-1x" : CmpLayoutPc4x.IsChecked == true ? "pc-4x"
                      : CmpLayoutPcBoth.IsChecked == true ? "pc-both" : "both";
        var args = new StringBuilder();
        args.Append(python.Value.prefix).Append(Q(System.IO.Path.Combine(refDir, "compare.py"))).Append(" video");
        args.Append(" --game ").Append(Q(CmpGame));
        if (CmpDisc is not null) args.Append(" --disc ").Append(Q(CmpDisc));
        args.Append(" --layout ").Append(layout).Append(" --title ").Append(Q(title)).Append(" --out ").Append(Q(outDir));
        if (CmpSelectedRecording is { } rec) args.Append(" --press ").Append(Q("@" + rec));
        else args.Append(" --frames 3600");
        if (CmpClipManual.IsChecked == true)
        {
            if (!double.TryParse(CmpClipFrom.Text, NumberStyles.Float, CultureInfo.InvariantCulture, out double a) ||
                !double.TryParse(CmpClipTo.Text, NumberStyles.Float, CultureInfo.InvariantCulture, out double b) || b <= a)
            {
                MessageBox.Show(this, "Give the part to show as two numbers of seconds, the second one larger.", "3DO to PC");
                return;
            }
            args.Append(" --clip ").Append(a.ToString(CultureInfo.InvariantCulture)).Append('-').Append(b.ToString(CultureInfo.InvariantCulture));
        }
        else if (double.TryParse(CmpMaxSeconds.Text, NumberStyles.Float, CultureInfo.InvariantCulture, out double max) && max > 0)
            args.Append(" --max-seconds ").Append(max.ToString(CultureInfo.InvariantCulture));

        // Keeping the console in step: re-measured every second unless turned off,
        // and a hand-set shift in frames for fine tuning by eye.
        if (CmpKeepInStep.IsChecked != true) args.Append(" --no-sync");
        if (CmpHd.IsChecked == true) args.Append(" --hd");
        if (CmpSmooth.IsChecked == true) args.Append(" --smooth");
        if (!int.TryParse(CmpNudge.Text.Trim(), NumberStyles.Integer, CultureInfo.InvariantCulture, out int nudge) ||
            Math.Abs(nudge) > 600)
        {
            MessageBox.Show(this, "Give the console offset as a whole number of frames between -600 and 600 (60 frames = 1 second).", "3DO to PC");
            return;
        }
        if (nudge != 0) args.Append(" --nudge ").Append(nudge.ToString(CultureInfo.InvariantCulture));

        var psi = new ProcessStartInfo(python.Value.exe, args.ToString())
        {
            UseShellExecute = false,
            CreateNoWindow = true,
            RedirectStandardOutput = true,
            RedirectStandardError = true,
            WorkingDirectory = refDir,
            StandardOutputEncoding = Encoding.UTF8,
            StandardErrorEncoding = Encoding.UTF8,
        };
        psi.Environment["PYTHONUNBUFFERED"] = "1";
        psi.Environment["PYTHONIOENCODING"] = "utf-8";

        _cmpBusy = true; _cmpCancelled = false; _cmpVideo = null; _cmpNote = null; CmpUpdateButtons();
        CmpProgress.IsIndeterminate = false;
        CmpProgress.Value = 0;
        CmpStatus.Text = $"Making the comparison of {title} (this takes a few minutes)…";
        CmpLog.Clear();
        CmpLog.AppendText(CmpStatus.Text + "\n");
        int rc = -1;
        try
        {
            using var p = new Process { StartInfo = psi, EnableRaisingEvents = true };
            p.OutputDataReceived += (_, ev) => { if (ev.Data is not null) Dispatcher.InvokeAsync(() => CmpLine(ev.Data)); };
            p.ErrorDataReceived += (_, ev) => { if (ev.Data is not null) Dispatcher.InvokeAsync(() => CmpLine(ev.Data)); };
            p.Start();
            _cmpProc = p;
            p.BeginOutputReadLine();
            p.BeginErrorReadLine();
            await p.WaitForExitAsync();
            rc = p.ExitCode;
        }
        catch (Exception ex) { CmpLog.AppendText("compare.py did not start: " + ex.Message + "\n"); }
        _cmpProc = null;
        _cmpBusy = false;

        // Keep the messages next to the video as "compare log.txt", so a run that
        // lines up badly can be looked at (or sent) without copying them by hand.
        // Lines still waiting to be shown are let through first.
        await Dispatcher.InvokeAsync(() => { }, System.Windows.Threading.DispatcherPriority.Background);
        try
        {
            Directory.CreateDirectory(outDir);
            string logFile = System.IO.Path.Combine(outDir, "compare log.txt");
            File.WriteAllText(logFile, CmpLog.Text, new UTF8Encoding(false));
            CmpLog.AppendText("These messages are saved in " + logFile + "\n");
            CmpLog.ScrollToEnd();
        }
        catch (Exception ex) { CmpLog.AppendText("Could not save these messages: " + ex.Message + "\n"); }

        if (rc == 0 && _cmpVideo is not null && File.Exists(_cmpVideo))
        {
            CmpProgress.Value = 100;
            CmpStatus.Text = "Done: " + System.IO.Path.GetFileName(_cmpVideo)
                + (_cmpNote is null ? "" : " - " + _cmpNote.Substring("note: ".Length));
        }
        else
        {
            CmpStatus.Text = _cmpCancelled ? "Cancelled." : "It stopped with an error; see the messages below.";
        }
        CmpUpdateButtons();
    }

    private void CmpLine(string line)
    {
        var m = Regex.Match(line, @"^PROGRESS (\d+)");
        if (m.Success)
        {
            CmpProgress.Value = Math.Min(100, int.Parse(m.Groups[1].Value, CultureInfo.InvariantCulture));
            return;
        }
        if (line.StartsWith("note: ", StringComparison.Ordinal)) _cmpNote = line.Trim();
        if (line.StartsWith("video:", StringComparison.Ordinal)) _cmpVideo = line.Substring(6).Trim();
        else if (line.Length > 0 && !char.IsWhiteSpace(line[0]) && !line.StartsWith("Traceback", StringComparison.Ordinal))
            CmpStatus.Text = line;
        CmpLog.AppendText(line + "\n");
        CmpLog.ScrollToEnd();
    }

    private void CmpCancel_Click(object sender, RoutedEventArgs e)
    {
        if (_cmpProc is null) return;
        _cmpCancelled = true;
        try { _cmpProc.Kill(entireProcessTree: true); } catch { }
    }

    private void CmpOpenVideo_Click(object sender, RoutedEventArgs e)
    {
        if (_cmpVideo is not null && File.Exists(_cmpVideo))
            Process.Start(new ProcessStartInfo(_cmpVideo) { UseShellExecute = true });
    }

    private void CmpOpenFolder_Click(object sender, RoutedEventArgs e) => OpenFolder(ComparisonsDir());
}
