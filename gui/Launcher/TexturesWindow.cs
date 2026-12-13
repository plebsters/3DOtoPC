// TexturesWindow.cs - make an HD texture pack for one game, on this PC.
//
//   1. Collect: while textures\dump exists next to the game, the game saves
//      every picture it draws there, once (see runtime/src/hd_textures.h).
//      "Play and collect" makes the folder and starts the game.
//   2. Upscale: each collected picture 4x into textures\ with Real-ESRGAN
//      (upscaler\ next to the launcher, on the graphics card through Vulkan),
//      or a built-in smooth or pixel-doubled enlargement when there is no
//      upscaler or graphics card. Transparent parts stay transparent.
//   3. Play at Detail 2x-4x (F12); the pause menu's "HD textures" compares.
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
    readonly string _tex, _dump, _kept;
    static readonly string UpscalerDir = Path.Combine(AppContext.BaseDirectory, "upscaler");
    static string UpscalerExe => Path.Combine(UpscalerDir, "realesrgan-ncnn-vulkan.exe");

    readonly TextBlock _status = new() { TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 4, 0, 10) };
    readonly Button _collect = new() { Padding = new Thickness(14, 6, 14, 6), Margin = new Thickness(0, 0, 8, 0) };
    readonly Button _stopCollect = new() { Content = "Stop collecting", Padding = new Thickness(12, 6, 12, 6) };
    readonly ComboBox _style = new() { Width = 300, Margin = new Thickness(0, 0, 8, 0) };
    readonly CheckBox _redo = new() { Content = "Redo pictures already in the pack", Margin = new Thickness(0, 6, 0, 0) };
    readonly Button _upscale = new() { Padding = new Thickness(14, 6, 14, 6), FontWeight = FontWeights.SemiBold };
    readonly ProgressBar _bar = new() { Height = 14, Margin = new Thickness(0, 8, 0, 0), Visibility = Visibility.Collapsed };
    readonly TextBlock _progress = new() { Foreground = Brushes.Gray, Margin = new Thickness(0, 4, 0, 0) };
    readonly ListBox _list = new() { Height = 260 };
    readonly Image _before = new() { Stretch = Stretch.Uniform }, _after = new() { Stretch = Stretch.Uniform };
    readonly Button _removePack = new() { Content = "Delete the pack", Padding = new Thickness(12, 6, 12, 6), Margin = new Thickness(0, 0, 8, 0) };
    CancellationTokenSource? _cancel;
    Process? _proc;

    enum Style { Detailed, Drawn, Fast, Smooth, Pixels }
    static readonly (Style s, string label, string? model)[] Styles =
    {
        (Style.Detailed, "Detailed: AI upscaling (walls, photos, painted art)", "realesrgan-x4plus"),
        (Style.Drawn, "Drawn art: AI upscaling for cartoons and sprites", "realesrgan-x4plus-anime"),
        (Style.Fast, "Fast: lighter AI upscaling", "realesr-animevideov3"),
        (Style.Smooth, "Smooth: no AI (works without a graphics card)", null),
        (Style.Pixels, "Pixel-doubled: looks like no pack (a check)", null),
    };

    public TexturesWindow(Game game, Action<Game> play)
    {
        _game = game; _play = play;
        _tex = Path.Combine(game.Folder, "textures");
        _dump = Path.Combine(_tex, "dump");
        _kept = Path.Combine(_tex, "collected");      // collected pictures while not collecting
        Title = $"HD textures · {game.Name}";
        Width = 820; SizeToContent = SizeToContent.Height; ResizeMode = ResizeMode.CanMinimize;
        WindowStartupLocation = WindowStartupLocation.CenterOwner;
        FontFamily = new FontFamily("Segoe UI");
        try { Icon = BitmapFrame.Create(new Uri("pack://application:,,,/3do2pc.ico")); } catch { }

        var root = new StackPanel { Margin = new Thickness(16) };
        root.Children.Add(new TextBlock { Text = "HD textures for " + game.Name, FontSize = 18, FontWeight = FontWeights.SemiBold });
        root.Children.Add(new TextBlock
        {
            Text = "Finer pictures for the game's walls, sprites and menus, shown when you play at Detail 2× or more (F12). " +
                   "Made here on your PC from the game's own pictures: keep the pack to yourself.",
            TextWrapping = TextWrapping.Wrap, Foreground = Brushes.Gray, Margin = new Thickness(0, 2, 0, 0),
        });
        root.Children.Add(_status);

        root.Children.Add(Heading("1.  Collect the game's pictures"));
        root.Children.Add(Note("Play the parts you want covered. Each picture the game shows is saved once (it costs nothing you'd notice)."));
        var row1 = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 6, 0, 0) };
        row1.Children.Add(_collect); row1.Children.Add(_stopCollect);
        root.Children.Add(row1);

        root.Children.Add(Heading("2.  Upscale them"));
        foreach (var st in Styles) _style.Items.Add(new ComboBoxItem { Content = st.label, Tag = st.s });
        _style.SelectedIndex = 0;
        var row2 = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 6, 0, 0) };
        row2.Children.Add(_style); row2.Children.Add(_upscale);
        root.Children.Add(row2);
        root.Children.Add(_redo);
        root.Children.Add(_bar);
        root.Children.Add(_progress);

        root.Children.Add(Heading("3.  Look at them"));
        var grid = new Grid { Margin = new Thickness(0, 6, 0, 0) };
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(250) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        var dark = new SolidColorBrush(Color.FromRgb(0x20, 0x20, 0x29));
        Border Pane(Image img, string label)
        {
            var g = new Grid();
            g.Children.Add(img);
            g.Children.Add(new TextBlock { Text = label, Foreground = Brushes.LightGray, Margin = new Thickness(6, 4, 0, 0), VerticalAlignment = VerticalAlignment.Top });
            return new Border { Background = dark, Margin = new Thickness(8, 0, 0, 0), Height = 260, Child = g };
        }
        RenderOptions.SetBitmapScalingMode(_before, BitmapScalingMode.NearestNeighbor);
        RenderOptions.SetBitmapScalingMode(_after, BitmapScalingMode.HighQuality);
        var p1 = Pane(_before, "The game's"); var p2 = Pane(_after, "The pack's");
        Grid.SetColumn(p1, 1); Grid.SetColumn(p2, 2);
        grid.Children.Add(_list); grid.Children.Add(p1); grid.Children.Add(p2);
        root.Children.Add(grid);

        var bottom = new DockPanel { Margin = new Thickness(0, 14, 0, 0), LastChildFill = false };
        var open = new Button { Content = "Open the folder", Padding = new Thickness(12, 6, 12, 6), Margin = new Thickness(0, 0, 8, 0) };
        var close = new Button { Content = "Close", Padding = new Thickness(16, 6, 16, 6), IsCancel = true };
        open.Click += (_, _) => { Directory.CreateDirectory(_tex); Process.Start(new ProcessStartInfo("explorer.exe", $"\"{_tex}\"") { UseShellExecute = true }); };
        close.Click += (_, _) => Close();
        var left = new StackPanel { Orientation = Orientation.Horizontal };
        left.Children.Add(open); left.Children.Add(_removePack);
        DockPanel.SetDock(left, Dock.Left); DockPanel.SetDock(close, Dock.Right);
        bottom.Children.Add(left); bottom.Children.Add(close);
        root.Children.Add(bottom);
        Content = root;

        _collect.Click += (_, _) => Collect();
        _stopCollect.Click += (_, _) => StopCollecting();
        _upscale.Click += async (_, _) => await UpscaleClick();
        _removePack.Click += (_, _) => RemovePack();
        _list.SelectionChanged += (_, _) => ShowPreview();
        Activated += (_, _) => { if (_cancel == null) Refresh(); };   // back from playing: new pictures
        Closing += (_, e) => { if (_cancel != null) { _cancel.Cancel(); try { _proc?.Kill(true); } catch { } } };
        Refresh();
    }

    static TextBlock Heading(string t) => new() { Text = t, FontSize = 14, FontWeight = FontWeights.SemiBold, Margin = new Thickness(0, 12, 0, 0) };
    static TextBlock Note(string t) => new() { Text = t, TextWrapping = TextWrapping.Wrap, Foreground = Brushes.Gray };

    bool Collecting => Directory.Exists(_dump);
    string? SourceDir => Directory.Exists(_dump) ? _dump : Directory.Exists(_kept) ? _kept : null;
    List<string> Collected() => SourceDir is { } d ? Directory.GetFiles(d, "*.png").OrderBy(f => f, StringComparer.OrdinalIgnoreCase).ToList() : new();
    HashSet<string> InPack() => Directory.Exists(_tex)
        ? Directory.GetFiles(_tex, "*.png").Select(f => Path.GetFileName(f)).ToHashSet(StringComparer.OrdinalIgnoreCase)
        : new HashSet<string>(StringComparer.OrdinalIgnoreCase);

    void Refresh()
    {
        var got = Collected();
        var pack = InPack();
        int todo = got.Count(f => !pack.Contains(Path.GetFileName(f)));
        bool ai = File.Exists(UpscalerExe);
        _status.Text = $"Pictures collected: {got.Count}.  In the pack: {pack.Count}.  Not upscaled yet: {todo}." +
                       (Collecting ? "  Collecting is on: playing adds pictures." : "") +
                       (ai ? "" : "  (The AI upscaler isn't installed here: Smooth and Pixel-doubled still work.)");
        _collect.Content = Collecting ? "Play (collecting)" : "Play and collect";
        _stopCollect.Visibility = Collecting ? Visibility.Visible : Visibility.Collapsed;
        _upscale.Content = _redo.IsChecked == true ? $"Upscale all {got.Count}" : todo > 0 ? $"Upscale {todo} pictures" : "Nothing new to upscale";
        _upscale.IsEnabled = got.Count > 0 && (todo > 0 || _redo.IsChecked == true);
        _removePack.IsEnabled = pack.Count > 0;
        string? sel = (_list.SelectedItem as ListBoxItem)?.Tag as string;
        _list.Items.Clear();
        foreach (var f in got)
        {
            string name = Path.GetFileName(f);
            var item = new ListBoxItem { Content = (pack.Contains(name) ? "✓  " : "     ") + Path.GetFileNameWithoutExtension(f) + "  " + SizeOf(f), Tag = f };
            _list.Items.Add(item);
            if (f == sel) _list.SelectedItem = item;
        }
        if (_list.SelectedItem == null && _list.Items.Count > 0) _list.SelectedIndex = 0;
        _redo.Checked -= RedoChanged; _redo.Unchecked -= RedoChanged;
        _redo.Checked += RedoChanged; _redo.Unchecked += RedoChanged;
    }
    void RedoChanged(object? s, RoutedEventArgs e) => Refresh();

    static string SizeOf(string png)
    {
        try { var d = BitmapDecoder.Create(new Uri(png), BitmapCreateOptions.DelayCreation, BitmapCacheOption.None); return $"{d.Frames[0].PixelWidth}×{d.Frames[0].PixelHeight}"; }
        catch { return ""; }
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
    }

    void Collect()
    {
        if (!Directory.Exists(_dump) && Directory.Exists(_kept))
            try { Directory.Move(_kept, _dump); } catch { }
        Directory.CreateDirectory(_dump);
        Refresh();
        _play(_game);
    }

    void StopCollecting()
    {
        try
        {
            if (Directory.Exists(_kept)) { foreach (var f in Directory.GetFiles(_dump)) File.Move(f, Path.Combine(_kept, Path.GetFileName(f)), true); Directory.Delete(_dump, true); }
            else Directory.Move(_dump, _kept);
        }
        catch (Exception ex) { MessageBox.Show(this, "Couldn't stop collecting:\n" + ex.Message, "HD textures"); }
        Refresh();
    }

    void RemovePack()
    {
        var pack = InPack();
        if (MessageBox.Show(this, $"Delete the {pack.Count} pictures of the pack? The collected pictures stay, so you can upscale them again.",
                            "HD textures", MessageBoxButton.OKCancel, MessageBoxImage.Question) != MessageBoxResult.OK) return;
        foreach (var n in pack) try { File.Delete(Path.Combine(_tex, n)); } catch { }
        Refresh(); ShowPreview();
    }

    async Task UpscaleClick()
    {
        if (_cancel != null) { _cancel.Cancel(); try { _proc?.Kill(true); } catch { } return; }
        var style = (Style)((ComboBoxItem)_style.SelectedItem).Tag;
        var pack = InPack();
        var todo = Collected().Where(f => _redo.IsChecked == true || !pack.Contains(Path.GetFileName(f))).ToList();
        if (todo.Count == 0) return;
        _cancel = new CancellationTokenSource();
        _upscale.Content = "Stop";
        _style.IsEnabled = _collect.IsEnabled = _removePack.IsEnabled = false;
        _bar.Visibility = Visibility.Visible; _bar.Maximum = todo.Count; _bar.Value = 0;
        var progress = new Progress<(int done, string what)>(p => { _bar.Value = p.done; _progress.Text = p.what; });
        string result;
        try { result = await Task.Run(() => Upscale(todo, style, progress, _cancel.Token)); }
        catch (OperationCanceledException) { result = "Stopped. The pictures done so far are in the pack."; }
        catch (Exception ex) { result = "Upscaling failed: " + ex.Message; }
        _cancel = null; _proc = null;
        _bar.Visibility = Visibility.Collapsed;
        _style.IsEnabled = _collect.IsEnabled = true;
        _progress.Text = result;
        Refresh(); ShowPreview();
    }

    // ---- the work (not on the window's thread) --------------------------------

    string Upscale(List<string> files, Style style, IProgress<(int, string)> progress, CancellationToken ct)
    {
        Directory.CreateDirectory(_tex);
        var model = Styles.First(s => s.s == style).model;
        string note = "";
        if (model != null)
        {
            if (!File.Exists(UpscalerExe)) { note = " The AI upscaler isn't installed: used Smooth instead."; style = Style.Smooth; }
            else
            {
                string? err = RunAi(files, model, progress, ct);
                if (err == null) return $"Done: {files.Count} pictures upscaled with {Styles.First(s => s.s == style).label.Split(':')[0]}. Play at Detail 2× or more (F12).";
                ct.ThrowIfCancellationRequested();
                note = $" The AI upscaler couldn't run here ({err}): used Smooth instead.";
                style = Style.Smooth;
            }
        }
        int done = 0;
        foreach (var f in files)
        {
            ct.ThrowIfCancellationRequested();
            var (px, w, h) = ReadBgra(f);
            var (up, uw, uh) = style == Style.Pixels ? Nearest(px, w, h, 4) : Bicubic(FillTransparent(px, w, h), w, h, 4);
            if (style != Style.Pixels) ApplyAlpha(up, uw, uh, px, w, h);
            WriteBgra(Path.Combine(_tex, Path.GetFileName(f)), up, uw, uh);
            progress.Report((++done, $"{done} of {files.Count}: {Path.GetFileName(f)}"));
        }
        return $"Done: {files.Count} pictures.{note} Play at Detail 2× or more (F12).";
    }

    /// Real-ESRGAN over a folder of the pictures (transparent parts filled in
    /// first, so the network doesn't pull the empty colour into the edges);
    /// then each result gets the picture's own transparency back. Null when
    /// it worked, else what went wrong.
    string? RunAi(List<string> files, string model, IProgress<(int, string)> progress, CancellationToken ct)
    {
        string work = Path.Combine(Path.GetTempPath(), "3do2pc-hd-" + Guid.NewGuid().ToString("N"));
        string inDir = Path.Combine(work, "in"), outDir = Path.Combine(work, "out");
        Directory.CreateDirectory(inDir); Directory.CreateDirectory(outDir);
        try
        {
            var src = new Dictionary<string, (byte[] px, int w, int h)>(StringComparer.OrdinalIgnoreCase);
            foreach (var f in files)
            {
                ct.ThrowIfCancellationRequested();
                var (px, w, h) = ReadBgra(f);
                src[Path.GetFileName(f)] = (px, w, h);
                var filled = FillTransparent(px, w, h);
                for (int i = 3; i < filled.Length; i += 4) filled[i] = 255;
                WriteBgra(Path.Combine(inDir, Path.GetFileName(f)), filled, w, h);
            }
            progress.Report((0, "Upscaling on the graphics card…"));
            var psi = new ProcessStartInfo(UpscalerExe)
            {
                UseShellExecute = false, CreateNoWindow = true, RedirectStandardError = true, RedirectStandardOutput = true,
                WorkingDirectory = UpscalerDir,
            };
            foreach (var a in new[] { "-i", inDir, "-o", outDir, "-n", model, "-s", "4", "-f", "png" }) psi.ArgumentList.Add(a);
            using var p = Process.Start(psi) ?? throw new InvalidOperationException("couldn't start it");
            _proc = p;
            var errText = new System.Text.StringBuilder();
            p.ErrorDataReceived += (_, e) => { if (e.Data != null) lock (errText) errText.AppendLine(e.Data); };
            p.OutputDataReceived += (_, e) => { };
            p.BeginErrorReadLine(); p.BeginOutputReadLine();
            while (!p.WaitForExit(400))
            {
                if (ct.IsCancellationRequested) { try { p.Kill(true); } catch { } ct.ThrowIfCancellationRequested(); }
                int n = Directory.GetFiles(outDir, "*.png").Length;
                progress.Report((n, $"Upscaled {n} of {files.Count} on the graphics card…"));
            }
            ct.ThrowIfCancellationRequested();
            var made = Directory.GetFiles(outDir, "*.png");
            if (p.ExitCode != 0 || made.Length == 0)
            {
                string e = errText.ToString();
                var line = e.Split('\n').Select(l => l.Trim()).LastOrDefault(l => l.Length > 0) ?? $"exit code {p.ExitCode}";
                if (e.Contains("vkCreateInstance", StringComparison.OrdinalIgnoreCase) || e.Contains("invalid gpu", StringComparison.OrdinalIgnoreCase))
                    line = "no graphics card with Vulkan found";
                return line;
            }
            int done = 0;
            foreach (var (name, s) in src)
            {
                ct.ThrowIfCancellationRequested();
                string o = Path.Combine(outDir, name);
                if (!File.Exists(o)) continue;
                var (up, uw, uh) = ReadBgra(o);
                ApplyAlpha(up, uw, uh, s.px, s.w, s.h);
                WriteBgra(Path.Combine(_tex, name), up, uw, uh);
                progress.Report((++done, $"{done} of {files.Count}: {name}"));
            }
            return null;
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
