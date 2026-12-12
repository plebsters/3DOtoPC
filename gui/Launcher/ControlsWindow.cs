// ControlsWindow.cs - choose which key and which controller button play each
// 3DO button. Writes the same controls.cfg a game reads (and changes itself
// with Shift+F2):
//   every game:     %APPDATA%\3DO to PC\controls.cfg
//   one game:       controls.cfg next to the game's .exe (wins over the other)
//   key.A=0x5A      a Windows virtual-key code (0 = none)
//   pad.A=A         A B X Y LB RB LT RT Start Back LS RS Up Down Left Right, or none
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Text;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;

namespace TdoLauncher;

public sealed class ButtonMap
{
    public static readonly string[] Names = { "Up", "Down", "Left", "Right", "A", "B", "C", "L", "R", "Play", "Stop" };
    public static readonly string[] Ids = { "Up", "Down", "Left", "Right", "A", "B", "C", "L", "R", "P", "X" };
    public const int Count = 11;

    // XInput button numbers; the triggers are Gamepad.TriggerLeft / TriggerRight.
    public static readonly (uint Bit, string Name)[] PadNames =
    {
        (0x1000, "A"), (0x2000, "B"), (0x4000, "X"), (0x8000, "Y"), (0x0100, "LB"), (0x0200, "RB"),
        (Gamepad.TriggerLeft, "LT"), (Gamepad.TriggerRight, "RT"), (0x0010, "Start"), (0x0020, "Back"),
        (0x0040, "LS"), (0x0080, "RS"), (0x0001, "Up"), (0x0002, "Down"), (0x0004, "Left"), (0x0008, "Right"),
    };
    static readonly uint[] DefaultKeys = { 0x26, 0x28, 0x25, 0x27, 'Z', 'X', 'C', 'A', 'S', 0x0D, 0x08 };
    static readonly uint[] DefaultPad = { 0x0001, 0x0002, 0x0004, 0x0008, 0x1000, 0x2000, 0x4000, 0x0100, 0x0200, 0x0010, 0x0020 };

    public uint[] Keys = (uint[])DefaultKeys.Clone();
    public uint[] Pad = (uint[])DefaultPad.Clone();

    public static ButtonMap Standard() => new();

    public static string AllGamesPath => Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "3DO to PC", "controls.cfg");
    public static string GamePath(Game g) => Path.Combine(Path.GetDirectoryName(g.ExePath) ?? g.Folder, "controls.cfg");

    /// The mapping in a file, on top of the standard one; null if the file isn't there.
    public static ButtonMap? Read(string path)
    {
        if (!File.Exists(path)) return null;
        var m = new ButtonMap();
        try
        {
            foreach (string raw in File.ReadAllLines(path))
            {
                string line = raw;
                int hash = line.IndexOf('#');
                if (hash >= 0) line = line[..hash];
                int dot = line.IndexOf('.'), eq = line.IndexOf('=');
                if (dot < 0 || eq < dot) continue;
                string kind = line[..dot].Trim(), id = line[(dot + 1)..eq].Trim(), val = line[(eq + 1)..].Trim();
                int i = Array.FindIndex(Ids, x => x.Equals(id, StringComparison.OrdinalIgnoreCase));
                if (i < 0) continue;
                if (kind == "key")
                {
                    uint v = 0;
                    if (val.StartsWith("0x", StringComparison.OrdinalIgnoreCase)) uint.TryParse(val[2..], System.Globalization.NumberStyles.HexNumber, null, out v);
                    else uint.TryParse(val, out v);
                    m.Keys[i] = v & 0xFF;
                }
                else if (kind == "pad")
                    m.Pad[i] = PadNames.FirstOrDefault(p => p.Name.Equals(val, StringComparison.OrdinalIgnoreCase)).Bit;
            }
        }
        catch { return null; }
        return m;
    }

    public void Write(string path)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        var sb = new StringBuilder();
        sb.Append("# 3DO to PC button mapping (Shift+F2 in a game changes it)\n");
        sb.Append("# key.<button>=<Windows virtual-key code, 0 = none>   pad.<button>=<controller button, or none>\n");
        for (int i = 0; i < Count; ++i) sb.Append($"key.{Ids[i]}=0x{Keys[i]:X2}    # {KeyName(Keys[i])}\n");
        for (int i = 0; i < Count; ++i) sb.Append($"pad.{Ids[i]}={(Pad[i] == 0 ? "none" : PadName(Pad[i]))}\n");
        File.WriteAllText(path, sb.ToString());
    }

    public static string PadName(uint bit) => bit == 0 ? "-" : PadNames.FirstOrDefault(p => p.Bit == bit).Name ?? "-";

    [DllImport("user32.dll")] static extern uint MapVirtualKeyW(uint code, uint mapType);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] static extern int GetKeyNameTextW(int lParam, StringBuilder name, int size);

    /// The same names the game shows (F2).
    public static string KeyName(uint vk)
    {
        if (vk == 0) return "-";
        switch (vk)
        {
            case 0x26: return "Up arrow"; case 0x28: return "Down arrow";
            case 0x25: return "Left arrow"; case 0x27: return "Right arrow";
            case 0x0D: return "Enter"; case 0x08: return "Backspace"; case 0x20: return "Space";
            case 0x21: return "Page Up"; case 0x22: return "Page Down";
            case 0x24: return "Home"; case 0x23: return "End"; case 0x2D: return "Insert"; case 0x2E: return "Delete";
        }
        try
        {
            int sc = (int)MapVirtualKeyW(vk, 0) << 16;
            var b = new StringBuilder(64);
            if (sc != 0 && GetKeyNameTextW(sc, b, 64) > 0) return b.ToString();
        }
        catch { }
        return $"Key {vk:X2}";
    }
}

public sealed class ControlsWindow : Window
{
    readonly Game? _game;
    readonly RadioButton _allGames = new() { Content = "Every game", Margin = new Thickness(0, 0, 16, 0), VerticalContentAlignment = VerticalAlignment.Center };
    readonly RadioButton _thisGame = new() { VerticalContentAlignment = VerticalAlignment.Center };
    readonly TextBlock _note = new() { Foreground = Brushes.Gray, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 6, 0, 0) };
    readonly Button[] _keyButtons = new Button[ButtonMap.Count], _padButtons = new Button[ButtonMap.Count];
    readonly Button _removeOwn = new() { Content = "Remove this game's own buttons", Padding = new Thickness(12, 6, 12, 6), Margin = new Thickness(0, 0, 8, 0) };
    readonly DispatcherTimer _padTimer = new() { Interval = TimeSpan.FromMilliseconds(30) };
    ButtonMap _map = new();
    int _row = -1;          // the row waiting for a press, -1 none
    bool _wantPad;          // ... for a controller button (else a key)
    uint _padHeld;          // controller buttons held when the wait began

    public ControlsWindow(Game? game)
    {
        _game = game;
        Title = "Buttons";
        Width = 560; SizeToContent = SizeToContent.Height; ResizeMode = ResizeMode.NoResize;
        WindowStartupLocation = WindowStartupLocation.CenterOwner;
        FontFamily = new FontFamily("Segoe UI");
        try { Icon = BitmapFrame.Create(new Uri("pack://application:,,,/3do2pc.ico")); } catch { }

        var root = new StackPanel { Margin = new Thickness(16) };

        var scope = new StackPanel { Orientation = Orientation.Horizontal };
        scope.Children.Add(new TextBlock { Text = "Buttons for:", Margin = new Thickness(0, 0, 12, 0), VerticalAlignment = VerticalAlignment.Center });
        scope.Children.Add(_allGames);
        if (game != null)
        {
            _thisGame.Content = game.Name + " only";
            scope.Children.Add(_thisGame);
        }
        root.Children.Add(scope);
        root.Children.Add(_note);

        var grid = new Grid { Margin = new Thickness(0, 14, 0, 0) };
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(110) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        grid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        void Cell(UIElement e, int r, int c) { Grid.SetRow(e, r); Grid.SetColumn(e, c); grid.Children.Add(e); }
        Cell(new TextBlock { Text = "3DO button", FontWeight = FontWeights.SemiBold, Margin = new Thickness(0, 0, 0, 6) }, 0, 0);
        Cell(new TextBlock { Text = "Keyboard", FontWeight = FontWeights.SemiBold, Margin = new Thickness(4, 0, 0, 6) }, 0, 1);
        Cell(new TextBlock { Text = "Controller", FontWeight = FontWeights.SemiBold, Margin = new Thickness(4, 0, 0, 6) }, 0, 2);
        for (int i = 0; i < ButtonMap.Count; ++i)
        {
            grid.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
            int row = i;
            Cell(new TextBlock { Text = ButtonMap.Names[i], VerticalAlignment = VerticalAlignment.Center }, i + 1, 0);
            _keyButtons[i] = new Button { Margin = new Thickness(4, 2, 4, 2), Padding = new Thickness(8, 4, 8, 4), Focusable = false };
            _padButtons[i] = new Button { Margin = new Thickness(4, 2, 4, 2), Padding = new Thickness(8, 4, 8, 4), Focusable = false };
            _keyButtons[i].Click += (_, _) => StartWait(row, false);
            _padButtons[i].Click += (_, _) => StartWait(row, true);
            Cell(_keyButtons[i], i + 1, 1);
            Cell(_padButtons[i], i + 1, 2);
        }
        root.Children.Add(grid);
        root.Children.Add(new TextBlock
        {
            Text = "Click a box, then press the key or controller button for it (Delete: none, Esc: leave it). " +
                   "The left stick always works as the D-pad; F1-F12 and Esc stay the game window's own keys. " +
                   "In a game, Shift+F2 changes these too.",
            Foreground = Brushes.Gray, TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 10, 0, 0),
        });

        var standard = new Button { Content = "Standard buttons", Padding = new Thickness(12, 6, 12, 6) };
        var save = new Button { Content = "Save", IsDefault = false, Padding = new Thickness(20, 6, 20, 6), Margin = new Thickness(0, 0, 8, 0) };
        var cancel = new Button { Content = "Cancel", Padding = new Thickness(16, 6, 16, 6) };
        standard.Click += (_, _) => { StopWait(); _map = ButtonMap.Standard(); ShowMap(); };
        save.Click += (_, _) => Save();
        cancel.Click += (_, _) => Close();
        _removeOwn.Click += (_, _) => RemoveOwn();
        var bar = new DockPanel { Margin = new Thickness(0, 16, 0, 0), LastChildFill = false };
        DockPanel.SetDock(standard, Dock.Left);
        bar.Children.Add(standard);
        var right = new StackPanel { Orientation = Orientation.Horizontal };
        right.Children.Add(_removeOwn);
        right.Children.Add(save);
        right.Children.Add(cancel);
        DockPanel.SetDock(right, Dock.Right);
        bar.Children.Add(right);
        root.Children.Add(bar);
        Content = root;

        _allGames.Checked += (_, _) => LoadScope();
        _thisGame.Checked += (_, _) => LoadScope();
        // A game that has its own buttons opens on them; else on every game's.
        if (game != null && File.Exists(ButtonMap.GamePath(game))) _thisGame.IsChecked = true;
        else _allGames.IsChecked = true;

        PreviewKeyDown += OnKey;
        _padTimer.Tick += (_, _) => PollPad();
        Closed += (_, _) => _padTimer.Stop();
    }

    bool ForGame => _thisGame.IsChecked == true && _game != null;

    void LoadScope()
    {
        StopWait();
        if (ForGame)
        {
            string own = ButtonMap.GamePath(_game!);
            _map = ButtonMap.Read(own) ?? ButtonMap.Read(ButtonMap.AllGamesPath) ?? ButtonMap.Standard();
            _note.Text = File.Exists(own)
                ? "This game has its own buttons; the ones for every game don't apply to it."
                : "This game uses the buttons for every game. Saving here gives it its own.";
            _removeOwn.Visibility = File.Exists(own) ? Visibility.Visible : Visibility.Collapsed;
        }
        else
        {
            _map = ButtonMap.Read(ButtonMap.AllGamesPath) ?? ButtonMap.Standard();
            _note.Text = "Used by every converted game, except games given their own buttons.";
            _removeOwn.Visibility = Visibility.Collapsed;
        }
        ShowMap();
    }

    void ShowMap()
    {
        for (int i = 0; i < ButtonMap.Count; ++i)
        {
            _keyButtons[i].Content = ButtonMap.KeyName(_map.Keys[i]);
            _padButtons[i].Content = ButtonMap.PadName(_map.Pad[i]);
            _keyButtons[i].FontWeight = _padButtons[i].FontWeight = FontWeights.Normal;
        }
    }

    void StartWait(int row, bool pad)
    {
        ShowMap();
        _row = row; _wantPad = pad;
        var b = pad ? _padButtons[row] : _keyButtons[row];
        b.Content = pad ? "Press a controller button…" : "Press a key…";
        b.FontWeight = FontWeights.SemiBold;
        if (pad) { _padHeld = Gamepad.ReadRaw(); _padTimer.Start(); }
        else _padTimer.Stop();
        Focus();
    }

    void StopWait() { _row = -1; _padTimer.Stop(); }

    void OnKey(object sender, KeyEventArgs e)
    {
        if (_row < 0) return;
        Key k = e.Key == Key.System ? e.SystemKey : e.Key;
        e.Handled = true;
        if (k == Key.Escape) { StopWait(); ShowMap(); return; }
        if (k == Key.Delete)
        {
            if (_wantPad) _map.Pad[_row] = 0; else _map.Keys[_row] = 0;
            StopWait(); ShowMap(); return;
        }
        if (_wantPad) return;                                           // waiting for the controller
        if (k is >= Key.F1 and <= Key.F24) return;                      // the game window's own keys
        if (k is Key.LeftShift or Key.RightShift or Key.LeftCtrl or Key.RightCtrl or Key.LeftAlt or Key.RightAlt) return;
        uint vk = (uint)KeyInterop.VirtualKeyFromKey(k);
        if (vk == 0 || vk > 0xFF) return;
        for (int i = 0; i < ButtonMap.Count; ++i) if (_map.Keys[i] == vk) _map.Keys[i] = 0;   // one 3DO button per key
        _map.Keys[_row] = vk;
        StopWait(); ShowMap();
    }

    void PollPad()
    {
        if (_row < 0 || !_wantPad) { _padTimer.Stop(); return; }
        uint now = Gamepad.ReadRaw();
        uint fresh = now & ~_padHeld;
        _padHeld = now;
        foreach (var (bit, _) in ButtonMap.PadNames)
        {
            if ((fresh & bit) == 0) continue;
            for (int i = 0; i < ButtonMap.Count; ++i) if (_map.Pad[i] == bit) _map.Pad[i] = 0;
            _map.Pad[_row] = bit;
            StopWait(); ShowMap();
            return;
        }
    }

    void Save()
    {
        StopWait();
        try
        {
            _map.Write(ForGame ? ButtonMap.GamePath(_game!) : ButtonMap.AllGamesPath);
            Close();
        }
        catch (Exception ex) { MessageBox.Show(this, $"Could not save the buttons:\n{ex.Message}", "3DO Launcher"); }
    }

    void RemoveOwn()
    {
        if (_game == null) return;
        try { File.Delete(ButtonMap.GamePath(_game)); }
        catch (Exception ex) { MessageBox.Show(this, $"Could not remove the file:\n{ex.Message}", "3DO Launcher"); return; }
        LoadScope();
    }
}
