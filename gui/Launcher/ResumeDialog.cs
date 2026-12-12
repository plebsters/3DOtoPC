// ResumeDialog.cs - "Continue where you left off, or start over?" when a game
// has a place saved from the last time it was closed (savestates\resume.state).
// Works with the mouse, the keyboard and the controller (left/right, A, B).
using System;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;

namespace TdoLauncher;

public sealed class ResumeDialog : Window
{
    public enum Choice { Cancel, Continue, StartOver }
    public Choice Result { get; private set; } = Choice.Cancel;

    readonly Button _continue = new() { Content = "▶  Continue", Padding = new Thickness(22, 8, 22, 8), Margin = new Thickness(0, 0, 10, 0), FontWeight = FontWeights.SemiBold, IsDefault = true };
    readonly Button _over = new() { Content = "Start over", Padding = new Thickness(18, 8, 18, 8) };
    readonly DispatcherTimer _pad = new() { Interval = TimeSpan.FromMilliseconds(50) };
    PadButtons _prev;

    public ResumeDialog(Game g, DateTime when)
    {
        Title = g.Name;
        SizeToContent = SizeToContent.WidthAndHeight; ResizeMode = ResizeMode.NoResize;
        WindowStartupLocation = WindowStartupLocation.CenterOwner;
        FontFamily = new FontFamily("Segoe UI"); FontSize = 13;
        Background = new SolidColorBrush(Color.FromRgb(0x20, 0x20, 0x29));
        Foreground = new SolidColorBrush(Color.FromRgb(0xF0, 0xF0, 0xF4));
        try { Icon = BitmapFrame.Create(new Uri("pack://application:,,,/3do2pc.ico")); } catch { }

        var root = new StackPanel { Margin = new Thickness(22, 18, 22, 18), MinWidth = 320 };
        root.Children.Add(new TextBlock { Text = g.Name, FontSize = 18, FontWeight = FontWeights.SemiBold });
        root.Children.Add(new TextBlock
        {
            Text = $"You left off {Game.Ago(when)} ({when:MMM d, h:mm tt}).",
            Foreground = new SolidColorBrush(Color.FromRgb(0x9A, 0x9A, 0xAA)), Margin = new Thickness(0, 4, 0, 16),
        });
        var buttons = new StackPanel { Orientation = Orientation.Horizontal };
        buttons.Children.Add(_continue);
        buttons.Children.Add(_over);
        root.Children.Add(buttons);
        Content = root;

        _continue.Click += (_, _) => Done(Choice.Continue);
        _over.Click += (_, _) => Done(Choice.StartOver);
        PreviewKeyDown += (_, e) =>
        {
            if (e.Key == Key.Escape) { Done(Choice.Cancel); e.Handled = true; }
            else if (e.Key is Key.Left or Key.Up) { _continue.Focus(); e.Handled = true; }
            else if (e.Key is Key.Right or Key.Down) { _over.Focus(); e.Handled = true; }
        };
        Loaded += (_, _) => { _continue.Focus(); _prev = Gamepad.Read(); _pad.Start(); };
        Closed += (_, _) => _pad.Stop();
        _pad.Tick += (_, _) =>
        {
            if (!IsActive) { _prev = Gamepad.Read(); return; }
            var now = Gamepad.Read();
            var pressed = now & ~_prev;
            _prev = now;
            if (pressed.HasFlag(PadButtons.Left) || pressed.HasFlag(PadButtons.Up)) _continue.Focus();
            else if (pressed.HasFlag(PadButtons.Right) || pressed.HasFlag(PadButtons.Down)) _over.Focus();
            else if (pressed.HasFlag(PadButtons.A) || pressed.HasFlag(PadButtons.Start))
                Done(_over.IsKeyboardFocused ? Choice.StartOver : Choice.Continue);
            else if (pressed.HasFlag(PadButtons.B) || pressed.HasFlag(PadButtons.Back)) Done(Choice.Cancel);
        };
    }

    void Done(Choice c) { Result = c; DialogResult = c != Choice.Cancel; }
}
