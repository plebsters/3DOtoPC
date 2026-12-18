// TexturesWindow.cs - make an HD texture pack for one game, on this PC, in
// one click: right-click a game in the launcher, "HD textures...".
//
//   Make an HD texture pack:
//     0. a game an older 3DO to PC made is updated first (it couldn't show a pack);
//     1. the pictures in the game's disc files are read ("3DO to PC CLI" textures:
//        standard cel and animation files, and formats of games it knows) into
//        textures\dump, named as the game names them when it draws them;
//     2. each is upscaled 4x into textures\ with Real-ESRGAN (upscaler\ next to
//        the launcher, on the graphics card through Vulkan), or a built-in smooth
//        enlargement without one; letters and dots are left as they are.
//   Then: play at Detail 4x. Optional: "Play and collect more" (while
//   textures\dump exists the game saves each new picture it draws there),
//   then "Upscale the new pictures". More options: the style, redoing, the
//   pictures with the game's version beside the pack's, deleting the pack.
// Everything stays on this PC: the pictures are the game's own art.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace TdoLauncher;

public sealed class TexturesWindow : Window
{
    readonly Game _game;
    readonly Action<Game> _play;
    readonly MainWindow _main;
    string _tex;                          // the pack folder (textures; textures\video while doing video frames)
    readonly string _dump;
    static readonly string UpscalerDir = Path.Combine(AppContext.BaseDirectory, "upscaler");
    static string UpscalerExe => Path.Combine(UpscalerDir, "realesrgan-ncnn-vulkan.exe");
    const int TinyPixels = 256;            // pictures smaller than 16x16 (letters, dots) stay as they are

    static readonly SolidColorBrush Accent = new(Color.FromRgb(0xE0, 0xB0, 0x40));
    readonly Border _oldBanner = new() { Background = new SolidColorBrush(Color.FromRgb(0xFF, 0xF1, 0xD0)), Padding = new Thickness(10), Margin = new Thickness(0, 10, 0, 0), CornerRadius = new CornerRadius(6) };
    readonly TextBlock _status = new() { TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 10, 0, 0), FontSize = 13 };
    readonly Button _make = new() { Padding = new Thickness(22, 10, 22, 10), FontSize = 15, FontWeight = FontWeights.SemiBold, Margin = new Thickness(0, 12, 0, 0), HorizontalAlignment = HorizontalAlignment.Left };
    readonly TextBlock _step = new() { Margin = new Thickness(0, 10, 0, 0), FontWeight = FontWeights.SemiBold };
    readonly ProgressBar _bar = new() { Height = 16, Margin = new Thickness(0, 6, 0, 0) };
    readonly TextBlock _progress = new() { Foreground = Brushes.Gray, Margin = new Thickness(0, 4, 0, 0), TextWrapping = TextWrapping.Wrap };
    readonly StackPanel _working = new() { Visibility = Visibility.Collapsed };
    readonly Border _done = new() { Background = new SolidColorBrush(Color.FromRgb(0xE6, 0xF4, 0xE6)), Padding = new Thickness(12), Margin = new Thickness(0, 12, 0, 0), CornerRadius = new CornerRadius(6), Visibility = Visibility.Collapsed };
    readonly TextBlock _doneText = new() { TextWrapping = TextWrapping.Wrap };
    readonly CheckBox _set4x = new() { Content = "Set the detail to 4× for me (all games; F12 changes it back)", IsChecked = true, Margin = new Thickness(0, 8, 0, 0) };
    readonly Button _collectMore = new() { Padding = new Thickness(14, 6, 14, 6), Margin = new Thickness(0, 6, 0, 0), HorizontalAlignment = HorizontalAlignment.Left };
    readonly ComboBox _style = new() { Width = 360, Margin = new Thickness(0, 0, 8, 0) };
    readonly CheckBox _redo = new() { Content = "Redo pictures already in the pack (another style)", Margin = new Thickness(0, 6, 0, 0) };
    // Movie frames too (textures\video\collect.txt switches it on for the collector and the
    // game). Off by default: each frame is upscaled on its own, so movies flickered and
    // looked strange.
    readonly CheckBox _movies = new() { Content = "Movies too (experimental: upscaled movies can flicker; Crash 'n Burn's are read from the disc, others while playing)", Margin = new Thickness(0, 4, 0, 0) };
    string MoviesFlag => Path.Combine(_tex, "video", "collect.txt");
    readonly CheckBox _tiny = new() { Content = "Upscale letters and dots too (smaller than 16×16; they usually look best as they are)", Margin = new Thickness(0, 4, 0, 0) };
    readonly ListBox _list = new() { Height = 230 };
    readonly Image _before = new() { Stretch = Stretch.Uniform }, _after = new() { Stretch = Stretch.Uniform };
    readonly Button _removePack = new() { Content = "Delete the pack", Padding = new Thickness(12, 6, 12, 6), Margin = new Thickness(0, 0, 8, 0) };
    CancellationTokenSource? _cancel;
    Process? _proc;
    bool _busy;
    readonly object _checkedLock = new();
    readonly HashSet<string> _logged = new();
    bool _logWritten;
    readonly Stopwatch _etaClock = new();
    int _etaFrom;                          // pictures already done when the clock started

    /// "  about 25 minutes left", from the pace so far (after 15 seconds and 3 pictures).
    string Eta(int done, int total)
    {
        double secs = _etaClock.Elapsed.TotalSeconds;
        int n = done - _etaFrom;
        if (secs < 15 || n < 3 || done >= total) return "";
        double left = secs / n * (total - done);
        string t = left < 90 ? "about a minute" : left < 3600 ? $"about {Math.Round(left / 60)} minutes"
                 : $"about {Math.Floor(left / 3600)} h {Math.Round(left % 3600 / 60)} min";
        return $"   ({t} left; Stop keeps what's done, and the button goes on from there)";
    }
    bool _styleChosen, _settingStyle;      // the person picked a style; we're setting it ourselves
    readonly StackPanel _aiOffRow = new();
    // One picture (the one in the preview): redo it in another style, edit it by hand, or drop it.
    readonly ComboBox _oneStyle = new() { Width = 230, Margin = new Thickness(0, 0, 6, 0) };
    readonly Button _oneRedo = new() { Content = "Redo this picture", Padding = new Thickness(10, 4, 10, 4), Margin = new Thickness(0, 0, 6, 0) };
    readonly Button _oneEdit = new() { Content = "Edit it…", Padding = new Thickness(10, 4, 10, 4), Margin = new Thickness(0, 0, 6, 0),
                                        ToolTip = "Opens the pack's picture in your image editor. Save it there (same name, same file); the game uses it next time it starts." };
    readonly Button _oneDrop = new() { Content = "Use the game's own", Padding = new Thickness(10, 4, 10, 4),
                                        ToolTip = "Takes this picture out of the pack: the game draws its own picture there again." };
    Dictionary<string, long> _missing = new(StringComparer.OrdinalIgnoreCase);
    readonly CheckBox _cpu = new()
    {
        Content = "Run the AI on the processor, not the graphics card (slower; Detailed can take a long time, Fast is about 30× quicker)",
        Margin = new Thickness(0, 6, 0, 0),
    };

    enum UpStyle { Detailed, Drawn, Fast, Smooth, Pixels }
    static readonly (UpStyle s, string label, string? model)[] Styles =
    {
        (UpStyle.Detailed, "Detailed: AI (walls, photos, painted art) - recommended on a graphics card", "realesrgan-x4plus"),
        (UpStyle.Drawn, "Drawn art: AI for cartoons and sprites", "realesrgan-x4plus-anime"),
        (UpStyle.Fast, "Fast: lighter AI (recommended on the processor)", "realesr-animevideov3"),
        (UpStyle.Smooth, "Smooth: no AI (works without a graphics card)", null),
        (UpStyle.Pixels, "Pixel-doubled: looks like no pack (a check)", null),
    };

    public TexturesWindow(Game game, Action<Game> play, MainWindow main)
    {
        _game = game; _play = play; _main = main;
        _tex = Path.Combine(game.Folder, "textures");
        _dump = Path.Combine(_tex, "dump");
        Title = $"HD textures · {game.Name}";
        Width = 760; SizeToContent = SizeToContent.Height; ResizeMode = ResizeMode.CanMinimize;
        WindowStartupLocation = WindowStartupLocation.CenterOwner;
        FontFamily = new FontFamily("Segoe UI");
        try { Icon = BitmapFrame.Create(new Uri("pack://application:,,,/3do2pc.ico")); } catch { }

        var root = new StackPanel { Margin = new Thickness(20) };
        var head = new StackPanel { Orientation = Orientation.Horizontal };
        head.Children.Add(new TextBlock { Text = "HD textures for " + game.Name, FontSize = 20, FontWeight = FontWeights.SemiBold });
        head.Children.Add(new Border
        {
            Background = new SolidColorBrush(Color.FromRgb(0xFF, 0xE0, 0xB0)), CornerRadius = new CornerRadius(4),
            Padding = new Thickness(6, 1, 6, 1), Margin = new Thickness(10, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center,
            Child = new TextBlock { Text = "Experimental", FontSize = 11, FontWeight = FontWeights.SemiBold },
            ToolTip = "New, and tried mostly on Escape from Monster Manor: some games may have pictures that aren't replaced or look out of place. HD textures in the pause menu switches the pack off.",
        });
        root.Children.Add(head);
        root.Children.Add(new TextBlock
        {
            Text = "Sharper, more detailed walls, sprites and menus, made from the game's own pictures by an AI upscaler here on your PC. " +
                   "You see them when the game draws at 4× detail.",
            TextWrapping = TextWrapping.Wrap, Foreground = Brushes.DimGray, Margin = new Thickness(0, 4, 0, 0),
        });

        var oldPanel = new StackPanel();
        oldPanel.Children.Add(new TextBlock
        {
            Text = "This game was made by an older version of 3DO to PC, which can't show HD textures. It will be updated first " +
                   "(a few minutes; its saves are kept).",
            TextWrapping = TextWrapping.Wrap,
        });
        _oldBanner.Child = oldPanel;
        root.Children.Add(_oldBanner);
        root.Children.Add(_status);
        root.Children.Add(_make);

        _working.Children.Add(_step);
        _working.Children.Add(_bar);
        _working.Children.Add(_progress);
        root.Children.Add(_working);

        var donePanel = new StackPanel();
        donePanel.Children.Add(new TextBlock { Text = "Your pack is ready", FontSize = 15, FontWeight = FontWeights.SemiBold });
        donePanel.Children.Add(_doneText);
        donePanel.Children.Add(_set4x);
        var playNow = new Button { Content = "▶  Play now", Padding = new Thickness(18, 7, 18, 7), Margin = new Thickness(0, 10, 0, 0), HorizontalAlignment = HorizontalAlignment.Left, FontWeight = FontWeights.SemiBold, Background = Accent };
        playNow.Click += (_, _) => { if (_set4x.IsChecked == true) SetDetail4x(); _play(_game); };
        donePanel.Children.Add(playNow);
        _done.Child = donePanel;
        root.Children.Add(_done);

        root.Children.Add(new TextBlock { Text = "Want more of the game covered?", FontSize = 14, FontWeight = FontWeights.SemiBold, Margin = new Thickness(0, 18, 0, 0) });
        root.Children.Add(new TextBlock
        {
            Text = "Some pictures are only made while the game runs. Play with collecting on: every new picture the game shows is saved " +
                   "(you won't notice it). Then come back here and press the button above to upscale the new ones.",
            TextWrapping = TextWrapping.Wrap, Foreground = Brushes.DimGray,
        });
        root.Children.Add(_collectMore);

        var more = new Expander { Header = "More options", Margin = new Thickness(0, 16, 0, 0) };
        var mp = new StackPanel { Margin = new Thickness(4, 6, 0, 0) };
        foreach (var st in Styles) _style.Items.Add(new ComboBoxItem { Content = st.label, Tag = st.s });
        _style.SelectedIndex = 0;
        _style.SelectionChanged += (_, _) => { if (!_settingStyle) _styleChosen = true; };
        _cpu.Checked += (_, _) => Refresh(); _cpu.Unchecked += (_, _) => Refresh();
        var sr = new StackPanel { Orientation = Orientation.Horizontal };
        sr.Children.Add(new TextBlock { Text = "Style:", VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 8, 0) });
        sr.Children.Add(_style);
        mp.Children.Add(sr);
        _aiOffRow.Children.Add(new TextBlock
        {
            Text = "The AI upscaler made this PC's graphics driver crash, so it runs on the processor here instead (slower, but it doesn't use the graphics card).",
            TextWrapping = TextWrapping.Wrap, Foreground = Brushes.DarkRed, Margin = new Thickness(0, 6, 0, 0),
        });
        var aiOn = new Button { Content = "Use the graphics card again (after updating the graphics driver)", Padding = new Thickness(10, 4, 10, 4), Margin = new Thickness(0, 4, 0, 0), HorizontalAlignment = HorizontalAlignment.Left };
        aiOn.Click += (_, _) =>
        {
            if (MessageBox.Show(this, "Last time the AI upscaler made the graphics driver crash; your screen may go black and the PC may need restarting. " +
                                      "Update the graphics driver first. Use the graphics card again?", "HD textures", MessageBoxButton.YesNo, MessageBoxImage.Warning) != MessageBoxResult.Yes) return;
            try { File.Delete(AiOffFile); } catch { }
            Refresh();
        };
        _aiOffRow.Children.Add(aiOn);
        mp.Children.Add(_aiOffRow);
        mp.Children.Add(_cpu);
        mp.Children.Add(_redo);
        mp.Children.Add(_tiny);
        mp.Children.Add(_movies);
        var grid = new Grid { Margin = new Thickness(0, 10, 0, 0) };
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(230) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        var dark = new SolidColorBrush(Color.FromRgb(0x20, 0x20, 0x29));
        Border Pane(Image img, string label)
        {
            var g = new Grid();
            g.Children.Add(img);
            g.Children.Add(new TextBlock { Text = label, Foreground = Brushes.LightGray, Margin = new Thickness(6, 4, 0, 0), VerticalAlignment = VerticalAlignment.Top });
            return new Border { Background = dark, Margin = new Thickness(8, 0, 0, 0), Height = 230, Child = g };
        }
        RenderOptions.SetBitmapScalingMode(_before, BitmapScalingMode.NearestNeighbor);
        RenderOptions.SetBitmapScalingMode(_after, BitmapScalingMode.HighQuality);
        var p1 = Pane(_before, "The game's"); var p2 = Pane(_after, "The pack's");
        Grid.SetColumn(p1, 1); Grid.SetColumn(p2, 2);
        grid.Children.Add(_list); grid.Children.Add(p1); grid.Children.Add(p2);
        mp.Children.Add(grid);
        var one = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(230 + 8, 8, 0, 0) };
        foreach (var st in Styles) _oneStyle.Items.Add(new ComboBoxItem { Content = st.label.Split(':')[0], Tag = st.s });
        _oneStyle.SelectedIndex = 1;      // Drawn: the usual reason to redo one
        one.Children.Add(new TextBlock { Text = "This picture:", VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 6, 0) });
        one.Children.Add(_oneStyle); one.Children.Add(_oneRedo); one.Children.Add(_oneEdit); one.Children.Add(_oneDrop);
        mp.Children.Add(one);
        mp.Children.Add(new TextBlock
        {
            Text = "• in the list: drawn without a replacement the last time you played with the pack on (most drawn first).",
            Foreground = Brushes.Gray, Margin = new Thickness(0, 4, 0, 0), TextWrapping = TextWrapping.Wrap,
        });
        var row = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 10, 0, 0) };
        var open = new Button { Content = "Open the folder", Padding = new Thickness(12, 6, 12, 6), Margin = new Thickness(0, 0, 8, 0) };
        open.Click += (_, _) => { Directory.CreateDirectory(_tex); Process.Start(new ProcessStartInfo("explorer.exe", $"\"{_tex}\"") { UseShellExecute = true }); };
        row.Children.Add(open); row.Children.Add(_removePack);
        mp.Children.Add(row);
        more.Content = mp;
        root.Children.Add(more);

        var close = new Button { Content = "Close", Padding = new Thickness(16, 6, 16, 6), IsCancel = true, HorizontalAlignment = HorizontalAlignment.Right, Margin = new Thickness(0, 14, 0, 0) };
        close.Click += (_, _) => Close();
        root.Children.Add(close);
        Content = new ScrollViewer { Content = root, VerticalScrollBarVisibility = ScrollBarVisibility.Auto, MaxHeight = SystemParameters.WorkArea.Height - 40 };

        _make.Click += async (_, _) => await MakeClick();
        _collectMore.Click += (_, _) => CollectMore();
        _removePack.Click += (_, _) => RemovePack();
        _list.SelectionChanged += (_, _) => ShowPreview();
        _oneRedo.Click += async (_, _) => await RedoOne();
        _oneEdit.Click += (_, _) => EditOne();
        _oneDrop.Click += (_, _) => DropOne();
        _redo.Checked += (_, _) => Refresh(); _redo.Unchecked += (_, _) => Refresh();
        _tiny.Checked += (_, _) => Refresh(); _tiny.Unchecked += (_, _) => Refresh();
        _movies.IsChecked = File.Exists(MoviesFlag);
        _movies.Checked += (_, _) =>
        {
            try
            {
                Directory.CreateDirectory(Path.GetDirectoryName(MoviesFlag)!);
                File.WriteAllText(MoviesFlag, "Movie frames are collected for upscaling while this file is here (HD textures: \"Movies too\").\r\n");
            }
            catch { }
        };
        _movies.Unchecked += (_, _) => { try { File.Delete(MoviesFlag); } catch { } };
        Activated += (_, _) => { if (!_busy) Refresh(); };   // back from playing: new pictures
        Closing += (_, _) => { _cancel?.Cancel(); try { _proc?.Kill(true); } catch { } };
        Refresh();
    }

    // ---- state -------------------------------------------------------------------

    bool Outdated()
    {
        string? id = _main.InstalledBuildId();
        if (id == null) return false;
        try
        {
            string cfg = Path.Combine(_game.Folder, "game.cfg");
            if (File.Exists(cfg))
                foreach (var l in File.ReadLines(cfg))
                    if (l.StartsWith("converter=", StringComparison.Ordinal)) return l[10..].Trim() != id;
        }
        catch { }
        return true;
    }
    List<string> Collected() => Directory.Exists(_dump) ? Directory.GetFiles(_dump, "*.png").OrderBy(f => f, StringComparer.OrdinalIgnoreCase).ToList() : new();
    HashSet<string> InPack() => Directory.Exists(_tex)
        ? Directory.GetFiles(_tex, "*.png").Select(f => Path.GetFileName(f)).ToHashSet(StringComparer.OrdinalIgnoreCase)
        : new HashSet<string>(StringComparer.OrdinalIgnoreCase);
    static bool IsTiny(string png)
    {
        try
        {
            // Our own stream, closed at once, so the file isn't left open (it may be deleted).
            using var fs = new FileStream(png, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
            var f = BitmapDecoder.Create(fs, BitmapCreateOptions.DelayCreation, BitmapCacheOption.None).Frames[0];
            int w = f.PixelWidth, h = f.PixelHeight;
            return w * h < TinyPixels || w < 4 || h < 4;
        }
        catch { return true; }
    }
    List<string> ToDo(List<string> got, HashSet<string> pack) =>
        got.Where(f => (_redo.IsChecked == true || !pack.Contains(Path.GetFileName(f))) && (_tiny.IsChecked == true || !IsTiny(f))).ToList();

    void Refresh()
    {
        var got = Collected();
        var pack = InPack();
        var todo = ToDo(got, pack);
        bool old = Outdated();
        _aiOffRow.Visibility = AiOff ? Visibility.Visible : Visibility.Collapsed;
        _cpu.Visibility = AiOff ? Visibility.Collapsed : Visibility.Visible;
        // On the processor Detailed takes about 10 seconds a full-screen picture (an RTX 5080's PC),
        // hours for a game; Fast is about 30 times quicker. Unless the person chose a style.
        if (!_styleChosen)
        {
            _settingStyle = true;
            var want = AiOff || _cpu.IsChecked == true ? UpStyle.Fast : UpStyle.Detailed;
            foreach (ComboBoxItem it in _style.Items) if ((UpStyle)it.Tag == want) _style.SelectedItem = it;
            _settingStyle = false;
        }
        _oldBanner.Visibility = old ? Visibility.Visible : Visibility.Collapsed;
        _status.Text = got.Count == 0 && pack.Count == 0
            ? "No pack yet. Press the button: it reads the game's pictures from its files and upscales them (a few minutes)."
            : $"Pictures found: {got.Count}.   In your pack: {pack.Count}." + (todo.Count > 0 && pack.Count > 0 ? $"   New, not upscaled yet: {todo.Count}." : "");
        if (!_busy)
        {
            _make.Content = pack.Count == 0 ? "✨  Make an HD texture pack" : todo.Count > 0 ? $"✨  Upscale the {todo.Count} new pictures" : "✨  Look for new pictures and update the pack";
            _make.Background = Accent;
            _make.IsEnabled = true;
        }
        _collectMore.Content = Directory.Exists(_dump) ? "▶  Play and collect more" : "▶  Play and collect";
        _removePack.IsEnabled = pack.Count > 0 && !_busy;
        _missing = ReadMissing();
        if (_missing.Count > 0)
        {
            int collected = _missing.Keys.Count(k => File.Exists(Path.Combine(_dump, k)));
            _status.Text += $"\nLast time you played, {_missing.Count} pictures (16×16 and up) had no replacement" +
                            (collected < _missing.Count ? $"; {_missing.Count - collected} of them weren't collected (play with collecting on)." : ".");
        }
        string? sel = (_list.SelectedItem as ListBoxItem)?.Tag as string;
        _list.Items.Clear();
        foreach (var f in got.OrderByDescending(f => _missing.TryGetValue(Path.GetFileName(f), out var c) && !pack.Contains(Path.GetFileName(f)) ? c : -1))
        {
            string name = Path.GetFileName(f);
            string mark = pack.Contains(name) ? "✓  " : _missing.ContainsKey(name) ? "•  " : "     ";
            var item = new ListBoxItem { Content = mark + Path.GetFileNameWithoutExtension(f), Tag = f };
            _list.Items.Add(item);
            if (f == sel) _list.SelectedItem = item;
        }
        if (_list.SelectedItem == null && _list.Items.Count > 0) _list.SelectedIndex = 0;
    }

    static BitmapSource? LoadImage(string path)
    {
        try
        {
            var b = new BitmapImage();
            b.BeginInit(); b.CacheOption = BitmapCacheOption.OnLoad; b.CreateOptions = BitmapCreateOptions.IgnoreImageCache;
            b.UriSource = new Uri(path); b.EndInit(); b.Freeze();
            return b;
        }
        catch { return null; }
    }

    void ShowPreview()
    {
        if ((_list.SelectedItem as ListBoxItem)?.Tag is not string f) { _before.Source = _after.Source = null; return; }
        _before.Source = LoadImage(f);
        string packed = Path.Combine(_tex, Path.GetFileName(f));
        _after.Source = File.Exists(packed) ? LoadImage(packed) : null;
        _oneRedo.IsEnabled = !_busy;
        _oneEdit.IsEnabled = _oneDrop.IsEnabled = File.Exists(packed) && !_busy;
    }

    /// textures\missing.txt, written by the game: "<name> <w> <h> <times drawn>" per line.
    Dictionary<string, long> ReadMissing()
    {
        var d = new Dictionary<string, long>(StringComparer.OrdinalIgnoreCase);
        try
        {
            string f = Path.Combine(_tex, "missing.txt");
            if (File.Exists(f))
                foreach (var l in File.ReadLines(f))
                {
                    if (l.StartsWith('#')) continue;
                    var p = l.Split(' ', StringSplitOptions.RemoveEmptyEntries);
                    if (p.Length >= 4 && long.TryParse(p[3], out long n)) d[p[0] + ".png"] = n;
                }
        }
        catch { }
        return d;
    }

    string? Selected => (_list.SelectedItem as ListBoxItem)?.Tag as string;

    async Task RedoOne()
    {
        if (_busy || Selected is not string f) return;
        _busy = true;
        _cancel = new CancellationTokenSource();
        var ct = _cancel.Token;
        var style = (UpStyle)((ComboBoxItem)_oneStyle.SelectedItem).Tag;
        bool cpu = _cpu.IsChecked == true;
        _oneRedo.IsEnabled = _make.IsEnabled = false;
        _working.Visibility = Visibility.Visible;
        _step.Text = "Redoing one picture…"; _bar.IsIndeterminate = true; _bar.Visibility = Visibility.Visible;
        string result;
        try
        {
            var progress = new Progress<(int done, string what)>(p => _progress.Text = p.what);
            result = await Task.Run(() => Upscale(new List<string> { f }, style, cpu, progress, ct));
        }
        catch (OperationCanceledException) { result = "Stopped."; }
        catch (Exception ex) { result = "That didn't work: " + ex.Message; }
        _busy = false; _cancel = null; _proc = null;
        _bar.IsIndeterminate = false; _bar.Visibility = Visibility.Collapsed; _step.Text = "";
        _progress.Text = result;
        Refresh(); ShowPreview();
    }

    void EditOne()
    {
        if (Selected is not string f) return;
        string packed = Path.Combine(_tex, Path.GetFileName(f));
        if (!File.Exists(packed)) return;
        try { Process.Start(new ProcessStartInfo(packed) { UseShellExecute = true, Verb = "edit" }); }
        catch
        {
            try { Process.Start(new ProcessStartInfo("mspaint.exe") { UseShellExecute = true, ArgumentList = { packed } }); }
            catch (Exception ex) { MessageBox.Show(this, "Couldn't open an image editor: " + ex.Message, "HD textures"); }
        }
    }

    void DropOne()
    {
        if (Selected is not string f) return;
        string b = Path.GetFileNameWithoutExtension(f);
        foreach (var ext in new[] { ".png", ".plut", ".rows" })
            try { File.Delete(Path.Combine(_tex, b + ext)); } catch { }
        Refresh(); ShowPreview();
    }

    void CollectMore()
    {
        Directory.CreateDirectory(_dump);
        Refresh();
        _play(_game);
    }

    void RemovePack()
    {
        var pack = InPack();
        if (MessageBox.Show(this, $"Delete the {pack.Count} pictures of the pack? The pictures found stay, so you can upscale them again.",
                            "HD textures", MessageBoxButton.OKCancel, MessageBoxImage.Question) != MessageBoxResult.OK) return;
        foreach (var n in pack)
            foreach (var ext in new[] { ".png", ".plut", ".rows" })
                try { File.Delete(Path.Combine(_tex, Path.GetFileNameWithoutExtension(n) + ext)); } catch { }
        _done.Visibility = Visibility.Collapsed;
        Refresh(); ShowPreview();
    }

    /// The detail setting every converted game reads (display.cfg, as F12 saves it).
    static void SetDetail4x()
    {
        try
        {
            string dir = Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "3DO to PC");
            Directory.CreateDirectory(dir);
            string file = Path.Combine(dir, "display.cfg");
            var lines = File.Exists(file) ? File.ReadAllLines(file).Where(l => !l.StartsWith("detail=", StringComparison.Ordinal)).ToList() : new List<string>();
            lines.Add("detail=4");
            File.WriteAllLines(file, lines);
        }
        catch { }
    }

    // ---- making the pack ----------------------------------------------------------

    async Task MakeClick()
    {
        if (_busy) { _cancel?.Cancel(); try { _proc?.Kill(true); } catch { } return; }
        _busy = true;
        _cancel = new CancellationTokenSource();
        var ct = _cancel.Token;
        _make.Content = "Stop"; _make.Background = null;
        _removePack.IsEnabled = _collectMore.IsEnabled = _style.IsEnabled = false;
        _done.Visibility = Visibility.Collapsed;
        _working.Visibility = Visibility.Visible;
        string result = "";
        bool ok = false;
        int removed = 0;
        int fromDisc = -1;            // pictures the disc files gave (-1: not known)
        try
        {
            bool old = Outdated();
            int steps = old ? 3 : 2, n = 1;
            if (old)
            {
                Step($"Step {n++} of {steps}: updating the game to this version of 3DO to PC (a few minutes)…", indeterminate: true);
                if (!await _main.UpdateOne(_game)) throw new InvalidOperationException("the game couldn't be updated (see update.log in its folder). Try again when it isn't running.");
            }
            ct.ThrowIfCancellationRequested();
            Step($"Step {n++} of {steps}: reading the game's pictures from its files…", indeterminate: true);
            string log = await Task.Run(() => ReadDiscFiles(ct));
            _progress.Text = log;
            var found = System.Text.RegularExpressions.Regex.Match(log, @"files: (\d+) pictures");
            if (found.Success) fromDisc = int.Parse(found.Groups[1].Value);
            ct.ThrowIfCancellationRequested();
            if (InPack().Count > 0)
            {
                _step.Text = "Checking the pack for broken pictures…";
                _bar.IsIndeterminate = false;
                var check = new Progress<(int done, int all)>(p => { _bar.Maximum = Math.Max(1, p.all); _bar.Value = p.done; _progress.Text = $"{p.done} of {p.all}"; });
                removed = await Task.Run(() => RemoveBroken(check, ct));
            }
            var pack = InPack();
            var todo = ToDo(Collected(), pack);
            if (todo.Count == 0) { result = pack.Count > 0 ? "No new pictures: the pack is up to date." : "No pictures were found in this game's files. Use \"Play and collect\" below, then press the button again."; ok = pack.Count > 0; }
            else
            {
                var style = (UpStyle)((ComboBoxItem)_style.SelectedItem).Tag;
                Step($"Step {n} of {steps}: upscaling {todo.Count} pictures…", indeterminate: false, max: todo.Count);
                var progress = new Progress<(int done, string what)>(p => { _bar.Value = p.done; _progress.Text = p.what; });
                bool cpu = _cpu.IsChecked == true;
                result = await Task.Run(() => Upscale(todo, style, cpu, progress, ct));
                ok = true;
            }
            // Video frames saved while playing, upscaled the same way next to them, where the
            // game draws them from: textures\video\dump (cels: Killing Time's actors) into
            // textures\video, textures\video\screen\dump (whole screens: its intro) into
            // textures\video\screen.
            foreach (var (vpack, what) in new[] { (Path.Combine(_tex, "video"), "video frames"),
                                                 (Path.Combine(_tex, "video", "screen"), "intro and movie screens") })
            {
                if (_movies.IsChecked != true) break;   // only with "Movies too"
                string vdump = Path.Combine(vpack, "dump");
                if (!Directory.Exists(vdump)) continue;
                var vdone = Directory.Exists(vpack)
                    ? Directory.GetFiles(vpack, "*.png").Select(f => Path.GetFileName(f)).ToHashSet(StringComparer.OrdinalIgnoreCase)
                    : new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                var vtodo = Directory.GetFiles(vdump, "*.png").Where(f => _redo.IsChecked == true || !vdone.Contains(Path.GetFileName(f)))
                                     .OrderBy(f => f, StringComparer.OrdinalIgnoreCase).ToList();
                if (vtodo.Count == 0) continue;
                ct.ThrowIfCancellationRequested();
                var style = (UpStyle)((ComboBoxItem)_style.SelectedItem).Tag;
                Step($"Upscaling {vtodo.Count} {what}…", indeterminate: false, max: vtodo.Count);
                var progress = new Progress<(int done, string what)>(p => { _bar.Value = p.done; _progress.Text = p.what; });
                bool cpu = _cpu.IsChecked == true;
                string pictures = _tex;
                _tex = vpack;
                string vres;
                try { vres = await Task.Run(() => Upscale(vtodo, style, cpu, progress, ct)); }
                finally { _tex = pictures; }
                result = (result.StartsWith("No new pictures") || result.Length == 0 ? "" : result + " ") +
                         char.ToUpper(what[0]) + what[1..] + ": " + vres;
                ok = true;
            }
        }
        catch (OperationCanceledException) { result = "Stopped. What was done so far is kept: press the button again to go on."; }
        catch (Exception ex) { result = "That didn't work: " + ex.Message; }
        // A game that keeps its art in its own format (Gex: 6 pictures from its files) is
        // pointed to collecting while playing, so nobody makes a pack of a handful and
        // wonders why the game looks the same.
        if (fromDisc >= 0 && fromDisc < 100 && Collected().Count < 100 && !result.Contains("Play and collect"))
            result += " Only a few pictures were found in this game's files: it keeps most of its art in its own format. " +
                      "Use \"Play and collect more\" below: it saves each picture as the game shows it. Then press the button again to upscale them.";
        if (removed > 0) result = $"{removed} broken pictures (black or noise from an earlier upscale) were made again. " + result;
        _busy = false; _cancel = null; _proc = null;
        _working.Visibility = Visibility.Collapsed;
        _collectMore.IsEnabled = _style.IsEnabled = true;
        int inPack = InPack().Count;
        if (ok && inPack > 0)
        {
            int frames = (Directory.Exists(Path.Combine(_tex, "video")) ? Directory.GetFiles(Path.Combine(_tex, "video"), "*.png").Length : 0) +
                         (Directory.Exists(Path.Combine(_tex, "video", "screen")) ? Directory.GetFiles(Path.Combine(_tex, "video", "screen"), "*.png").Length : 0);
            _doneText.Text = $"{result}\n\nYour pack has {inPack} pictures{(frames > 0 ? $" and {frames} video frames" : "")}. Start the game and play at 4× detail (F12 changes the detail). " +
                             "In the game, Esc opens the menu, where \"HD textures\" switches the pack off and on so you can compare.";
            _done.Visibility = Visibility.Visible;
        }
        else
        {
            _working.Visibility = Visibility.Visible;     // why nothing was made stays on show
            _step.Text = ""; _bar.Visibility = Visibility.Collapsed;
            _progress.Text = result;
        }
        Refresh(); ShowPreview();
    }

    void Step(string text, bool indeterminate, int max = 1)
    {
        _step.Text = text;
        _bar.Visibility = Visibility.Visible;
        _bar.IsIndeterminate = indeterminate;
        _bar.Maximum = max; _bar.Value = 0;
        _progress.Text = "";
    }

    /// "3DO to PC CLI" textures <game>: the pictures in the disc files into textures\dump.
    string ReadDiscFiles(CancellationToken ct)
    {
        string cli = MainWindow.CliExe;
        if (!File.Exists(cli)) return "(3DO to PC CLI.exe isn't next to the launcher: only pictures collected while playing can be used.)";
        var psi = new ProcessStartInfo(cli) { UseShellExecute = false, CreateNoWindow = true, RedirectStandardOutput = true, RedirectStandardError = true, WorkingDirectory = Path.GetDirectoryName(cli)! };
        psi.ArgumentList.Add("textures"); psi.ArgumentList.Add(_game.Folder);
        using var p = Process.Start(psi);
        if (p == null) return "";
        _proc = p;
        string outText = p.StandardOutput.ReadToEnd() + p.StandardError.ReadToEnd();
        p.WaitForExit();
        ct.ThrowIfCancellationRequested();
        return outText.Trim().Split('\n').LastOrDefault()?.Trim() ?? "";
    }

    string Upscale(List<string> files, UpStyle style, bool cpu, IProgress<(int, string)> progress, CancellationToken ct)
    {
        Directory.CreateDirectory(_tex);
        _logWritten = false;
        _etaClock.Restart(); _etaFrom = 0;
        var model = Styles.First(s => s.s == style).model;
        string note = "";
        var smooth = files;
        if (model != null)
        {
            if (!File.Exists(UpscalerExe)) note = " The AI upscaler isn't installed here, so they were enlarged smoothly instead.";
            else
            {
                // On the processor when asked, or when the graphics driver crashed here before.
                bool onCpu = cpu || AiOff;
                var (bad, err, lost) = RunAiChecked(files, model, onCpu, progress, ct);
                ct.ThrowIfCancellationRequested();
                if (lost)
                {
                    // The driver dropped it: the rest on the processor, never the card again.
                    note = " Your graphics driver crashed while running the AI upscaler, so it was stopped straight away and the rest were done on the processor. " +
                           "From now on it runs on the processor on this PC (More options).";
                    progress.Report((files.Count - bad.Count, "The graphics driver crashed: going on with the processor…"));
                    (bad, err, _) = RunAiChecked(bad, model, true, progress, ct);
                    ct.ThrowIfCancellationRequested();
                }
                smooth = bad;
                if (err != null && err.Contains("invalid gpu", StringComparison.OrdinalIgnoreCase) && (onCpu || lost))
                    note += " This copy of the upscaler can't run on the processor (it's an older one), so they were enlarged smoothly instead.";
                else if (err != null) note = $" The AI upscaler couldn't run on this PC ({err}), so they were enlarged smoothly instead.";
                else if (bad.Count > files.Count / 2)
                    note = $" The AI upscaler gave broken pictures (black or noise) for {bad.Count} of them on this graphics card, so those were enlarged smoothly instead. " +
                           "Updating the graphics driver may help; or choose the Smooth style under More options.";
                else if (bad.Count > 0) note = $" {bad.Count} the AI upscaler got wrong were enlarged smoothly instead.";
                if (smooth.Count == 0) return $"{files.Count} pictures upscaled.{note}";
                style = UpStyle.Smooth;
            }
        }
        int done = 0;
        foreach (var f in smooth)
        {
            ct.ThrowIfCancellationRequested();
            var (px, w, h) = ReadBgra(f);
            byte[] up; int uw, uh;
            if (style == UpStyle.Pixels) (up, uw, uh) = Nearest(px, w, h, 4);
            else
            {
                var pd = Pad(FillTransparent(px, w, h), w, h);           // repeating textures: wrapped (see Repeats)
                var (bu, bw, bh) = Bicubic(pd.img, pd.w, pd.h, 4);
                (up, uw, uh) = Crop(bu, bw, bh, pd.px, pd.py, w, h, 4);
            }
            if (style != UpStyle.Pixels) ApplyAlpha(up, uw, uh, px, w, h);
            Save(f, up, uw, uh);
            progress.Report((++done, $"Enlarging smoothly: {done} of {smooth.Count}"));
        }
        return $"{files.Count} pictures done.{note}";
    }

    /// The upscaled picture into the pack, with the dump's colours and rows beside it.
    void Save(string source, byte[] px, int w, int h)
    {
        string name = Path.GetFileName(source);
        WriteBgra(Path.Combine(_tex, name), px, w, h);
        lock (_checkedLock) try { File.AppendAllLines(Path.Combine(_tex, "checked.txt"), new[] { name }); } catch { }
        foreach (var ext in new[] { ".plut", ".rows" })
        {
            string side = Path.ChangeExtension(source, ext);
            if (File.Exists(side)) File.Copy(side, Path.Combine(_tex, Path.GetFileNameWithoutExtension(name) + ext), true);
        }
    }

    /// Pack pictures that are far off the picture they were made from (made
    /// before results were checked: some graphics drivers give the AI upscaler
    /// black or noise) are deleted, so they're made again. Each picture is
    /// checked once (textures\checked.txt lists them).
    int RemoveBroken(IProgress<(int, int)> progress, CancellationToken ct)
    {
        string list = Path.Combine(_tex, "checked.txt");
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        try { if (File.Exists(list)) foreach (var l in File.ReadAllLines(list)) seen.Add(l.Trim()); } catch { }
        var names = InPack().Where(n => !seen.Contains(n) && File.Exists(Path.Combine(_dump, n))).ToList();
        int removed = 0, done = 0;
        var ok = new List<string>();
        foreach (var n in names)
        {
            ct.ThrowIfCancellationRequested();
            try
            {
                var (src, w, h) = ReadBgra(Path.Combine(_dump, n));
                var (up, uw, uh) = ReadBgra(Path.Combine(_tex, n));
                if (Distance(src, w, h, up, uw, uh) > BrokenDistance)
                {
                    foreach (var ext in new[] { ".png", ".plut", ".rows" })
                        try { File.Delete(Path.Combine(_tex, Path.GetFileNameWithoutExtension(n) + ext)); } catch { }
                    ++removed;
                }
                else ok.Add(n);
            }
            catch { }
            if (++done % 10 == 0 || done == names.Count) progress.Report((done, names.Count));
        }
        try { File.AppendAllLines(list, ok); } catch { }
        return removed;
    }

    /// How far an upscaled picture is from the one it was made from: each block
    /// of the big picture that covers one source pixel is averaged and compared
    /// with that pixel (opaque pixels only), 0-255. A good upscale stays close
    /// (a few levels); the broken output some graphics drivers give with the
    /// AI upscaler (all black, or coloured noise) is far off.
    static double Distance(byte[] src, int w, int h, byte[] up, int uw, int uh)
    {
        double sum = 0; long n = 0;
        int step = Math.Max(1, (w * h) / 40000);          // big pictures: every few pixels is enough
        for (int i = 0; i < w * h; i += step)
        {
            if (src[i * 4 + 3] < 128) continue;
            int x = i % w, y = i / w;
            int x0 = x * uw / w, x1 = Math.Max(x0 + 1, (x + 1) * uw / w), y0 = y * uh / h, y1 = Math.Max(y0 + 1, (y + 1) * uh / h);
            double b = 0, g = 0, r = 0; int c = 0;
            for (int yy = y0; yy < y1 && yy < uh; ++yy)
                for (int xx = x0; xx < x1 && xx < uw; ++xx)
                {
                    int k = (yy * uw + xx) * 4; b += up[k]; g += up[k + 1]; r += up[k + 2]; ++c;
                }
            if (c == 0) continue;
            int s = i * 4;
            sum += Math.Abs(b / c - src[s]) + Math.Abs(g / c - src[s + 1]) + Math.Abs(r / c - src[s + 2]);
            n += 3;
        }
        return n == 0 ? 0 : sum / n;
    }
    const double BrokenDistance = 20;   // average levels off: AI upscales measured 0-11 (Monster Manor, EDSR), broken Real-ESRGAN output 80-147 (Road Rash)

    /// Where a crash of the graphics driver is remembered: while this file
    /// exists the AI upscaler isn't run on this PC (Smooth is used) until the
    /// person turns it back on under More options.
    static string AiOffFile => Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData), "3DO to PC", "upscaler-off.txt");
    static bool AiOff => File.Exists(AiOffFile);

    /// Real-ESRGAN, checked: every result is compared with its picture, and
    /// what's broken is returned to be enlarged smoothly. The pictures go in
    /// batches of 64, one upscaler run each. If the graphics driver drops the
    /// upscaler ("vkQueueSubmit failed -4", device lost) the run is stopped at
    /// once and nothing more is sent to the graphics card: on an RTX 5080 the
    /// first loss blacked out the rest of the run, and retrying made the card
    /// cut out until a reboot. The PC is remembered (AiOffFile).
    /// err: the upscaler didn't run at all.
    (List<string> bad, string? err, bool lost) RunAiChecked(List<string> files, string model, bool cpu, IProgress<(int, string)> progress, CancellationToken ct)
    {
        const int Batch = 64;
        var log = new System.Text.StringBuilder();
        _logged.Clear();
        var bad = new List<string>();
        try
        {
            for (int b = 0; b < files.Count; b += Batch)
            {
                ct.ThrowIfCancellationRequested();
                var part = files.GetRange(b, Math.Min(Batch, files.Count - b));
                var r = RunAi(part, model, cpu, b, files.Count, progress, ct, log);
                if (r.lost)
                {
                    bad.AddRange(r.bad);
                    bad.AddRange(files.Skip(b + part.Count));
                    log.AppendLine("The graphics driver dropped the upscaler: stopped; on this PC it runs on the processor from now on.");
                    try
                    {
                        Directory.CreateDirectory(Path.GetDirectoryName(AiOffFile)!);
                        File.WriteAllText(AiOffFile, $"The graphics driver dropped the AI upscaler (device lost) on {DateTime.Now:yyyy-MM-dd HH:mm} while making textures for {_game.Name}.\r\n");
                    }
                    catch { }
                    return (bad, null, true);
                }
                if (cpu && r.crashed && part.Count > 1)
                {
                    // On the processor a retry can't hurt the graphics card: one picture at a time,
                    // so one picture the upscaler can't take doesn't cost the whole batch.
                    var retry = r.err != null ? part : r.bad;
                    log.AppendLine($"  {retry.Count} pictures again, one at a time");
                    int k = 0, fails = 0;
                    foreach (var f in retry)
                    {
                        ct.ThrowIfCancellationRequested();
                        progress.Report((b + k, $"Trying again one at a time: {++k} of {retry.Count}"));
                        var one = RunAi(new List<string> { f }, model, true, b, files.Count, null, ct, log);
                        if (one.err != null || one.bad.Count > 0) { bad.Add(f); ++fails; }
                    }
                    if (b == 0 && fails == retry.Count && r.err != null) return (files, r.err, false);   // it doesn't run at all
                    continue;
                }
                if (r.err != null)
                {
                    if (b == 0) return (files, r.err, false);    // didn't run at all
                    bad.AddRange(part);
                    continue;
                }
                bad.AddRange(r.bad);
            }
            return (bad, null, false);
        }
        finally
        {
            // A second run (on the processor, after a crash) adds to the first one's log.
            try
            {
                if (_logWritten) File.AppendAllText(Path.Combine(_tex, "upscaler.log"), log.ToString());
                else File.WriteAllText(Path.Combine(_tex, "upscaler.log"), log.ToString());
                _logWritten = true;
            }
            catch { }
        }
    }

    /// Real-ESRGAN over a folder of the pictures (transparent parts filled in
    /// first, so the network doesn't pull the empty colour into the edges);
    /// then each result gets the picture's own transparency back and is saved
    /// if it's close to the picture. Returns the pictures that weren't saved,
    /// an error when it didn't run, and the graphics cards it listed.
    /// One run of the upscaler over a folder; its exit code, what it printed, and whether
    /// the graphics driver dropped it (then it's stopped at once). tick: pictures done so far.
    (int exitCode, string errAll, bool lost) RunUpscaler(string inDir, string outDir, string model, bool cpu, int count,
                                                          CancellationToken ct, System.Text.StringBuilder log, Action<int>? tick)
    {
        var psi = new ProcessStartInfo(UpscalerExe)
        {
            UseShellExecute = false, CreateNoWindow = true, RedirectStandardError = true, RedirectStandardOutput = true,
            WorkingDirectory = UpscalerDir,
        };
        // Smaller tiles and one thread each for load/work/save: shorter, lighter jobs on the
        // graphics card (a long one can trip Windows' GPU timeout and drop the device).
        var args = new List<string> { "-i", inDir, "-o", outDir, "-n", model, "-s", "4", "-f", "png" };
        if (cpu)
            // The processor (-g -1: no Vulkan at all), with all its cores; one loading and one saving thread.
            args.AddRange(new[] { "-g", "-1", "-j", $"1:{Math.Max(1, Environment.ProcessorCount)}:1" });
        else
            args.AddRange(new[] { "-t", "128", "-j", "1:1:1" });
        foreach (var a in args) psi.ArgumentList.Add(a);
        log.AppendLine($"> realesrgan-ncnn-vulkan {string.Join(' ', args.Select(a => a.Contains(' ') ? $"\"{a}\"" : a))}   ({count} pictures)");
        using var p = Process.Start(psi) ?? throw new InvalidOperationException("couldn't start it");
        _proc = p;
        var errText = new System.Text.StringBuilder();
        bool lostNow = false;
        p.ErrorDataReceived += (_, e) =>
        {
            if (e.Data == null) return;
            lock (errText) errText.AppendLine(e.Data);
            // Device lost: stop the upscaler at once; every further submit to the card fails, and keeping at it can take the card down.
            if (!lostNow && (e.Data.Contains("failed -4", StringComparison.Ordinal) || e.Data.Contains("DEVICE_LOST", StringComparison.OrdinalIgnoreCase)))
            {
                lostNow = true;
                try { p.Kill(true); } catch { }
            }
        };
        p.OutputDataReceived += (_, e) => { };
        p.BeginErrorReadLine(); p.BeginOutputReadLine();
        while (!p.WaitForExit(400))
        {
            if (ct.IsCancellationRequested) { try { p.Kill(true); } catch { } ct.ThrowIfCancellationRequested(); }
            tick?.Invoke(Directory.GetFiles(outDir, "*.png").Length);
        }
        p.WaitForExit();
        ct.ThrowIfCancellationRequested();
        string errAll;
        lock (errText) errAll = errText.ToString();
        return (p.ExitCode, errAll, lostNow);
    }

    (List<string> bad, string? err, bool lost, bool crashed) RunAi(List<string> files, string model, bool cpu, int doneBefore, int total,
                                                    IProgress<(int, string)>? progress, CancellationToken ct, System.Text.StringBuilder log)
    {
        string work = Path.Combine(Path.GetTempPath(), "3do2pc-hd-" + Guid.NewGuid().ToString("N"));
        string inDir = Path.Combine(work, "in"), outDir = Path.Combine(work, "out");
        string maskIn = Path.Combine(work, "mask-in"), maskOut = Path.Combine(work, "mask-out");
        Directory.CreateDirectory(inDir); Directory.CreateDirectory(outDir);
        var bad = new List<string>();
        int masks = 0;
        try
        {
            var src = new Dictionary<string, (string path, byte[] px, int w, int h)>(StringComparer.OrdinalIgnoreCase);
            var pads = new Dictionary<string, (int px, int py)>(StringComparer.OrdinalIgnoreCase);   // wrapped repeating textures
            foreach (var f in files)
            {
                ct.ThrowIfCancellationRequested();
                var (px, w, h) = ReadBgra(f);
                src[Path.GetFileName(f)] = (f, px, w, h);
                var pd = Pad(FillTransparent(px, w, h), w, h);          // repeating textures: wrapped (see Repeats)
                if (pd.px != 0 || pd.py != 0) pads[Path.GetFileName(f)] = (pd.px, pd.py);
                var filled = pd.img;
                for (int i = 3; i < filled.Length; i += 4) filled[i] = 255;
                WriteBgra(Path.Combine(inDir, Path.GetFileName(f)), filled, pd.w, pd.h);
                // A sprite's outline: its transparency as a black-and-white picture, upscaled too
                // (with Fast: a mask needs no more), so the edge follows the shape instead of
                // the original pixels' steps.
                bool holes = false;
                for (int i = 3; i < px.Length; i += 4) if (px[i] < 255) { holes = true; break; }
                if (holes)
                {
                    Directory.CreateDirectory(maskIn); Directory.CreateDirectory(maskOut);
                    var mk = new byte[px.Length];
                    for (int i = 0; i < px.Length; i += 4) { byte v = px[i + 3] >= 128 ? (byte)255 : (byte)0; mk[i] = mk[i + 1] = mk[i + 2] = v; mk[i + 3] = 255; }
                    WriteBgra(Path.Combine(maskIn, Path.GetFileName(f)), mk, w, h);
                    ++masks;
                }
            }
            string where = cpu ? "on the processor" : "on your graphics card";
            progress?.Report((doneBefore, $"Working {where}: {doneBefore} of {total}"));
            var (exitCode, errAll, lostNow) = RunUpscaler(inDir, outDir, model, cpu, files.Count, ct, log,
                n => progress?.Report((doneBefore + n, $"Working {where}: {doneBefore + n} of {total}{Eta(doneBefore + n, total)}")));
            // The card list it prints: "[0 NVIDIA GeForce GTX 1650]  queueC=..." (the progress lines are "12.50%").
            foreach (var line in errAll.Split('\n').Select(x => x.Trim()).Where(x => x.Length > 0 && !x.EndsWith('%')))
            {
                if (_logged.Add(line)) log.AppendLine(line);      // each message once (a lost device repeats one thousands of times)
            }
            var made = Directory.GetFiles(outDir, "*.png");
            if (lostNow) { log.AppendLine("  device lost: stopped"); return (files, null, true, false); }
            if (masks > 0 && made.Length > 0)
            {
                progress?.Report((doneBefore + made.Length, $"Outlines of {masks} sprites {where}…"));
                var mr = RunUpscaler(maskIn, maskOut, "realesr-animevideov3", cpu, masks, ct, log, null);
                if (mr.lost) { log.AppendLine("  device lost (outlines): stopped"); return (files, null, true, false); }
                if (mr.exitCode != 0) log.AppendLine($"  outlines: exit code {mr.exitCode}; the simple ones used");
            }
            // Crashed (e.g. 0xC0000005, an access violation: exit code -1073741819).
            bool crashed = exitCode < 0 || (uint)exitCode >= 0xC0000000u;
            if (crashed) log.AppendLine($"  the upscaler crashed (exit code {exitCode})");
            if (exitCode != 0 && made.Length == 0)
            {
                var why = errAll.Split('\n').Select(x => x.Trim()).LastOrDefault(x => x.Length > 0 && !x.EndsWith('%')) ?? $"exit code {exitCode}";
                if (errAll.Contains("vkCreateInstance", StringComparison.OrdinalIgnoreCase) || errAll.Contains("invalid gpu", StringComparison.OrdinalIgnoreCase))
                    why = "no graphics card with Vulkan found";
                return (files, crashed ? $"the upscaler crashed (exit code {exitCode})" : why, false, crashed);
            }
            int done = 0, good = 0;
            foreach (var (name, s) in src)
            {
                ct.ThrowIfCancellationRequested();
                string o = Path.Combine(outDir, name);
                if (!File.Exists(o)) { bad.Add(s.path); continue; }
                var (up, uw, uh) = ReadBgra(o);
                if (pads.TryGetValue(name, out var pad)) (up, uw, uh) = Crop(up, uw, uh, pad.px, pad.py, s.w, s.h, 4);
                double d = Distance(s.px, s.w, s.h, up, uw, uh);
                if (d > BrokenDistance) { bad.Add(s.path); log.AppendLine($"  {name}: {d:F0} levels off, not used"); }
                else
                {
                    string mo = Path.Combine(maskOut, name);
                    if (!(File.Exists(mo) && ApplyMask(up, uw, uh, mo))) ApplyAlpha(up, uw, uh, s.px, s.w, s.h);
                    Save(s.path, up, uw, uh); ++good;
                }
                ++done;
            }
            log.AppendLine($"  {good} good, {bad.Count} broken");
            return (bad, null, false, crashed);
        }
        finally { try { Directory.Delete(work, true); } catch { } }
    }

    static (byte[] px, int w, int h) ReadBgra(string path)
    {
        using var fs = File.OpenRead(path);
        var frame = BitmapDecoder.Create(fs, BitmapCreateOptions.PreservePixelFormat, BitmapCacheOption.OnLoad).Frames[0];
        var conv = new FormatConvertedBitmap(frame, PixelFormats.Bgra32, null, 0);
        int w = conv.PixelWidth, h = conv.PixelHeight;
        var px = new byte[w * h * 4];
        conv.CopyPixels(px, w * 4, 0);
        return (px, w, h);
    }

    static void WriteBgra(string path, byte[] px, int w, int h)
    {
        var bmp = BitmapSource.Create(w, h, 96, 96, PixelFormats.Bgra32, null, px, w * 4);
        var enc = new PngBitmapEncoder();
        enc.Frames.Add(BitmapFrame.Create(bmp));
        string tmp = path + ".tmp";
        using (var fs = File.Create(tmp)) enc.Save(fs);
        File.Move(tmp, path, true);
    }

    /// Transparent pixels take the colour of the nearest opaque one.
    // ---- repeating textures ------------------------------------------------------
    // Walls and floors repeat one picture side by side. An upscaler doesn't know that and
    // treats the picture's edges as edges, so where two copies meet a seam can show. A
    // picture that repeats is wrapped around itself (Pad: a strip of its far side added
    // to each side) before upscaling and the strips cut off afterwards (Crop), so its
    // edges are made knowing what comes next.
    //
    // Repeats across: no transparency, and the jump from its last column to its first
    // no bigger than the biggest jump between neighbouring columns inside it (the same
    // down). Monster Manor: its stone walls both ways, the bookshelves across; the
    // full-screen pictures and the door with its frame not. Wrapping one that doesn't
    // repeat only lets the upscaler see a little of its other side near the edges.
    const int WrapPad = 16;                 // pixels of the picture's far side added to each side
    static (bool x, bool y) Repeats(byte[] px, int w, int h)
    {
        if (w < 8 || h < 8) return (false, false);
        for (int i = 3; i < px.Length; i += 4) if (px[i] != 255) return (false, false);
        double ColDiff(int x0, int x1) { double s = 0; for (int y = 0; y < h; ++y) for (int c = 0; c < 3; ++c) s += Math.Abs(px[(y * w + x0) * 4 + c] - px[(y * w + x1) * 4 + c]); return s / (h * 3); }
        double RowDiff(int y0, int y1) { double s = 0; for (int x = 0; x < w; ++x) for (int c = 0; c < 3; ++c) s += Math.Abs(px[(y0 * w + x) * 4 + c] - px[(y1 * w + x) * 4 + c]); return s / (w * 3); }
        double maxX = 0, maxY = 0;
        for (int x = 0; x + 1 < w; ++x) maxX = Math.Max(maxX, ColDiff(x, x + 1));
        for (int y = 0; y + 1 < h; ++y) maxY = Math.Max(maxY, RowDiff(y, y + 1));
        return (ColDiff(w - 1, 0) <= maxX, RowDiff(h - 1, 0) <= maxY);
    }
    /// The picture with WrapPad pixels of its far side around it where it repeats
    /// (px, py: the strips added on each side across and down).
    static (byte[] img, int w, int h, int px, int py) Pad(byte[] src, int w, int h)
    {
        var (rx, ry) = Repeats(src, w, h);
        int px = rx ? Math.Min(WrapPad, w) : 0, py = ry ? Math.Min(WrapPad, h) : 0;
        if (px == 0 && py == 0) return (src, w, h, 0, 0);
        int W = w + 2 * px, H = h + 2 * py;
        var o = new byte[W * H * 4];
        for (int y = 0; y < H; ++y)
        {
            int sy = Math.Clamp(((y - py) % h + h) % h, 0, h - 1);
            for (int x = 0; x < W; ++x)
            {
                int sx = ((x - px) % w + w) % w;
                Buffer.BlockCopy(src, (sy * w + sx) * 4, o, (y * W + x) * 4, 4);
            }
        }
        return (o, W, H, px, py);
    }
    /// The upscaled picture without the added strips (k: the scale).
    static (byte[], int, int) Crop(byte[] up, int uw, int uh, int px, int py, int w, int h, int k)
    {
        if (px == 0 && py == 0) return (up, uw, uh);
        int W = w * k, H = h * k, ox = px * uw / (w + 2 * px), oy = py * uh / (h + 2 * py);
        W = Math.Min(W, uw - ox); H = Math.Min(H, uh - oy);
        var o = new byte[W * H * 4];
        for (int y = 0; y < H; ++y) Buffer.BlockCopy(up, ((y + oy) * uw + ox) * 4, o, y * W * 4, W * 4);
        return (o, W, H);
    }

    static byte[] FillTransparent(byte[] px, int w, int h)
    {
        var o = (byte[])px.Clone();
        var q = new Queue<int>();
        var done = new bool[w * h];
        for (int i = 0; i < w * h; ++i) if (px[i * 4 + 3] >= 128) { done[i] = true; q.Enqueue(i); }
        if (q.Count == 0 || q.Count == w * h) return o;
        while (q.Count > 0)
        {
            int i = q.Dequeue(), x = i % w, y = i / w;
            void Go(int nx, int ny)
            {
                if (nx < 0 || ny < 0 || nx >= w || ny >= h) return;
                int j = ny * w + nx;
                if (done[j]) return;
                done[j] = true;
                o[j * 4] = o[i * 4]; o[j * 4 + 1] = o[i * 4 + 1]; o[j * 4 + 2] = o[i * 4 + 2];
                q.Enqueue(j);
            }
            Go(x - 1, y); Go(x + 1, y); Go(x, y - 1); Go(x, y + 1);
        }
        return o;
    }

    /// The upscaled picture gets the original's transparency, enlarged smoothly
    /// and cut at half (edges follow the picture, not the pixel grid).
    /// The upscaled outline (a black-and-white picture) as the transparency: half grey and
    /// up is opaque, like the 3DO's on-or-off transparency. False if it doesn't fit.
    static bool ApplyMask(byte[] up, int uw, int uh, string maskPath)
    {
        try
        {
            var (mk, mw, mh) = ReadBgra(maskPath);
            if (mw != uw || mh != uh) return false;
            for (int i = 0; i < uw * uh; ++i)
            {
                int g = (mk[i * 4] + mk[i * 4 + 1] + mk[i * 4 + 2]) / 3;
                up[i * 4 + 3] = g >= 128 ? (byte)255 : (byte)0;
            }
            return true;
        }
        catch { return false; }
    }

    static void ApplyAlpha(byte[] up, int uw, int uh, byte[] src, int w, int h)
    {
        bool any = false;
        for (int i = 3; i < src.Length; i += 4) if (src[i] < 255) { any = true; break; }
        for (int y = 0; y < uh; ++y)
            for (int x = 0; x < uw; ++x)
            {
                byte a = 255;
                if (any)
                {
                    double u = (x + 0.5) * w / uw - 0.5, v = (y + 0.5) * h / uh - 0.5;
                    int x0 = (int)Math.Floor(u), y0 = (int)Math.Floor(v);
                    double fx = u - x0, fy = v - y0, s = 0;
                    for (int k = 0; k < 4; ++k)
                    {
                        int sx = Math.Clamp(x0 + (k & 1), 0, w - 1), sy = Math.Clamp(y0 + (k >> 1), 0, h - 1);
                        double wt = ((k & 1) != 0 ? fx : 1 - fx) * ((k >> 1) != 0 ? fy : 1 - fy);
                        s += wt * src[(sy * w + sx) * 4 + 3];
                    }
                    a = s >= 128 ? (byte)255 : (byte)0;
                }
                up[(y * uw + x) * 4 + 3] = a;
            }
    }

    static (byte[], int, int) Nearest(byte[] px, int w, int h, int k)
    {
        int W = w * k, H = h * k;
        var o = new byte[W * H * 4];
        for (int y = 0; y < H; ++y)
            for (int x = 0; x < W; ++x)
                Buffer.BlockCopy(px, ((y / k) * w + x / k) * 4, o, (y * W + x) * 4, 4);
        return (o, W, H);
    }

    /// Catmull-Rom bicubic enlargement (colour only; alpha is set afterwards).
    static (byte[], int, int) Bicubic(byte[] px, int w, int h, int k)
    {
        int W = w * k, H = h * k;
        var o = new byte[W * H * 4];
        static double Cr(double t, double a, double b, double c, double d) =>
            b + 0.5 * t * (c - a + t * (2 * a - 5 * b + 4 * c - d + t * (3 * (b - c) + d - a)));
        for (int y = 0; y < H; ++y)
        {
            double v = (y + 0.5) / k - 0.5; int y0 = (int)Math.Floor(v); double fy = v - y0;
            for (int x = 0; x < W; ++x)
            {
                double u = (x + 0.5) / k - 0.5; int x0 = (int)Math.Floor(u); double fx = u - x0;
                for (int c = 0; c < 3; ++c)
                {
                    double R(int dy)
                    {
                        int sy = Math.Clamp(y0 + dy, 0, h - 1);
                        double P(int dx) => px[(sy * w + Math.Clamp(x0 + dx, 0, w - 1)) * 4 + c];
                        return Cr(fx, P(-1), P(0), P(1), P(2));
                    }
                    o[(y * W + x) * 4 + c] = (byte)Math.Clamp(Math.Round(Cr(fy, R(-1), R(0), R(1), R(2))), 0, 255);
                }
                o[(y * W + x) * 4 + 3] = 255;
            }
        }
        return (o, W, H);
    }
}
