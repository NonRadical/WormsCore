using System.IO;
using System.IO.Compression;
using System.Text.Json.Nodes;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Threading;
using Microsoft.Win32;

namespace TeamBuilder;

public partial class MainWindow : Window {
    const string ClipFormat = "TeamBuilder.Clips", ImageFormat = "TeamBuilder.Image";
    static readonly string SettingsPath = Path.Combine(AppContext.BaseDirectory, "settings.json");

    readonly Team team = new();
    readonly DispatcherTimer saveTimer = new() { Interval = TimeSpan.FromMilliseconds(400) };
    readonly System.Media.SoundPlayer player = new();
    readonly DispatcherTimer volumeTimer = new() { Interval = TimeSpan.FromMilliseconds(300) };
    JsonObject settings = new();
    Point down;

    public MainWindow() {
        InitializeComponent();
        DataContext = team;
        if (WormPreview.Available) RenderOptions.SetBitmapScalingMode(HatPreview, BitmapScalingMode.NearestNeighbor);
        team.Changed += () => { saveTimer.Stop(); saveTimer.Start(); };
        saveTimer.Tick += (_, _) => Save();
        volumeTimer.Tick += (_, _) => { volumeTimer.Stop(); Remember("volume", Math.Round(Volume.Value)); };
        try { settings = JsonNode.Parse(File.ReadAllText(SettingsPath)) as JsonObject ?? new JsonObject(); } catch { }
        try { Volume.Value = settings["volume"]?.GetValue<double>() ?? 50; } catch { }
        string last = settings["last"]?.ToString() ?? "";
        if (last.Length > 0 && File.Exists(Path.Combine(last, "team.json"))) OpenTeam(last);
    }

    void Remember(string name, JsonNode value) {
        settings[name] = value;
        try { File.WriteAllText(SettingsPath, settings.ToJsonString()); } catch { }
    }

    void OpenTeam(string folder) {
        Save();
        try { team.Load(folder); }
        catch (Exception error) {
            MessageBox.Show(this, $"Could not read the team in {folder}:\n{error.Message}", Title);
            return;
        }
        Remember("last", folder);
        Welcome.Visibility = Visibility.Collapsed;
        Editor.Visibility = Visibility.Visible;
        Title = $"Worm Team Builder - {folder}";
        if (team.Worms.Count > 0) WormList.SelectedIndex = 0;
        ShowTarget();
        Say("Opened");
    }

    //Writes the team's two files; every change lands here a moment later.
    void Save() {
        saveTimer.Stop();
        if (team.Folder.Length == 0) return;
        try {
            team.Save();
            Say("Saved");
        }
        catch (Exception error) { Status.Text = $"Could not save: {error.Message}"; }
    }

    void Say(string what) {
        var notes = new List<string> { what };
        if (team.Name.Trim().Length == 0) notes.Add("the team needs a name");
        if (team.Worms.Count == 0) notes.Add("the roster is empty");
        if (team.OverBudget) notes.Add("stats are over the pool, the game will scale them down");
        else if (team.Remaining > 0 && team.Worms.Count > 0) notes.Add($"{team.Remaining} stat points unspent, the game will spread them over the roster");
        Status.Text = string.Join("  |  ", notes);
        BudgetLabel.Foreground = team.OverBudget ? Brushes.OrangeRed : WormName.Foreground;
    }

    void Window_Closing(object sender, System.ComponentModel.CancelEventArgs e) {
        Save();
        Remember("volume", Math.Round(Volume.Value));
    }

    //The worm picked in the roster, or the team when none is.
    void ShowTarget() {
        var worm = WormList.SelectedItem as Worm;
        WormPanel.DataContext = worm;
        WormPanel.Visibility = worm != null ? Visibility.Visible : Visibility.Collapsed;
        TeamPanel.Visibility = worm == null ? Visibility.Visible : Visibility.Collapsed;
        VoicePanel.DataContext = worm != null ? worm.Voice : team.Voice;
        VoiceTitle.Text = worm != null ? "This worm's own voice lines" : "The team's voice lines";
    }

    void WormList_SelectionChanged(object sender, SelectionChangedEventArgs e) => ShowTarget();
    void TeamVoice_Click(object sender, RoutedEventArgs e) => WormList.SelectedItem = null;

    void New_Click(object sender, RoutedEventArgs e) {
        var dialog = new OpenFolderDialog { Title = "Pick or make an empty folder for the new team" };
        if (dialog.ShowDialog(this) != true) return;
        string folder = dialog.FolderName;
        bool fresh = !File.Exists(Path.Combine(folder, "team.json"));
        if (fresh && Directory.EnumerateFileSystemEntries(folder).Any()
            && MessageBox.Show(this, "That folder is not empty. Make the team in it anyway?", Title, MessageBoxButton.YesNo) != MessageBoxResult.Yes) return;
        OpenTeam(folder);
        if (!fresh) return;
        for (int i = 0; i < 4; ++i) team.AddWorm();
        WormList.SelectedIndex = 0;
    }

    void Open_Click(object sender, RoutedEventArgs e) {
        var dialog = new OpenFolderDialog { Title = "Open a team folder" };
        if (dialog.ShowDialog(this) != true) return;
        if (!File.Exists(Path.Combine(dialog.FolderName, "team.json"))
            && MessageBox.Show(this, "No team.json in that folder. Start a team there?", Title, MessageBoxButton.YesNo) != MessageBoxResult.Yes) return;
        OpenTeam(dialog.FolderName);
    }

    void Export_Click(object sender, RoutedEventArgs e) {
        Save();
        var dialog = new SaveFileDialog { Filter = "Zip|*.zip", FileName = new DirectoryInfo(team.Folder).Name + ".zip" };
        if (dialog.ShowDialog(this) != true) return;
        try {
            if (File.Exists(dialog.FileName)) File.Delete(dialog.FileName);
            ZipFile.CreateFromDirectory(team.Folder, dialog.FileName, CompressionLevel.Optimal, true);
            Say($"Exported to {dialog.FileName}");
        }
        catch (Exception error) { MessageBox.Show(this, $"Could not write the zip:\n{error.Message}", Title); }
    }

    void Install_Click(object sender, RoutedEventArgs e) {
        Save();
        string game = settings["game"]?.ToString() ?? "";
        if (!File.Exists(Path.Combine(game, "WA.exe"))) {
            var dialog = new OpenFolderDialog { Title = "Pick the Worms Armageddon folder (the one with WA.exe)" };
            if (dialog.ShowDialog(this) != true) return;
            game = dialog.FolderName;
            if (!File.Exists(Path.Combine(game, "WA.exe"))) {
                MessageBox.Show(this, "There is no WA.exe in that folder.", Title);
                return;
            }
            Remember("game", game);
        }
        string target = Path.Combine(game, "User", "Teams", new DirectoryInfo(team.Folder).Name);
        if (Path.GetFullPath(target).Equals(Path.GetFullPath(team.Folder), StringComparison.OrdinalIgnoreCase)) {
            Say("This team already is in the game's folder");
            return;
        }
        if (Directory.Exists(target) && MessageBox.Show(this, $"{target} exists. Replace its files with this team's?", Title, MessageBoxButton.YesNo) != MessageBoxResult.Yes) return;
        try {
            foreach (string file in Directory.EnumerateFiles(team.Folder, "*", SearchOption.AllDirectories)) {
                string copy = Path.Combine(target, Path.GetRelativePath(team.Folder, file));
                Directory.CreateDirectory(Path.GetDirectoryName(copy)!);
                File.Copy(file, copy, true);
            }
            Say($"Installed to {target}");
        }
        catch (Exception error) { MessageBox.Show(this, $"Could not install:\n{error.Message}", Title); }
    }

    void AddWorm_Click(object sender, RoutedEventArgs e) {
        var worm = team.AddWorm();
        if (worm == null) { Say($"A team has {Team.MaxWorms} worms at most"); return; }
        WormList.SelectedItem = worm;
        WormName.Focus();
        WormName.SelectAll();
    }

    void RemoveWorm_Click(object sender, RoutedEventArgs e) {
        if (WormList.SelectedItem is not Worm worm) return;
        int at = team.Worms.IndexOf(worm);
        team.Worms.Remove(worm);
        WormList.SelectedIndex = Math.Min(at, team.Worms.Count - 1);
    }

    void Move(int by) {
        int at = WormList.SelectedIndex, to = at + by;
        if (at < 0 || to < 0 || to >= team.Worms.Count) return;
        team.Worms.Move(at, to);
        WormList.SelectedIndex = to;
    }

    void MoveUp_Click(object sender, RoutedEventArgs e) => Move(-1);
    void MoveDown_Click(object sender, RoutedEventArgs e) => Move(1);
    void ClearHat_Click(object sender, RoutedEventArgs e) { if (WormList.SelectedItem is Worm worm) worm.Hat = ""; }

    //What a drop carries: names from one of the bins, or files from outside, which go into the bin first.
    List<string> Dropped(DragEventArgs e, string format, string extension, Func<string, string> import) {
        var names = new List<string>();
        if (e.Data.GetData(format) is string[] carried) names.AddRange(carried);
        else if (e.Data.GetData(DataFormats.FileDrop) is string[] files)
            foreach (string file in files.Where(f => Path.GetExtension(f).Equals(extension, StringComparison.OrdinalIgnoreCase)))
                try { names.Add(import(file)); }
                catch (Exception error) { Status.Text = $"Could not add {Path.GetFileName(file)}: {error.Message}"; }
        e.Handled = true;
        return names;
    }

    static void Accept(DragEventArgs e, string format) {
        e.Effects = e.Data.GetDataPresent(format) || e.Data.GetDataPresent(DataFormats.FileDrop) ? DragDropEffects.Copy : DragDropEffects.None;
        e.Handled = true;
    }

    void Slot_DragOver(object sender, DragEventArgs e) => Accept(e, ClipFormat);
    void Hat_DragOver(object sender, DragEventArgs e) => Accept(e, ImageFormat);

    void Slot_Drop(object sender, DragEventArgs e) {
        if ((sender as FrameworkElement)?.DataContext is not LineSlot slot) return;
        foreach (string clip in Dropped(e, ClipFormat, ".wav", team.ImportClip)) slot.Add(clip);
    }

    void Hat_Drop(object sender, DragEventArgs e) {
        if (WormList.SelectedItem is not Worm worm) return;
        var images = Dropped(e, ImageFormat, ".png", team.ImportImage);
        if (images.Count > 0) worm.Hat = images[0];
    }

    //An image dropped on a worm in the roster becomes its hat.
    void WormList_Drop(object sender, DragEventArgs e) {
        if (Under<ListBoxItem>(e.OriginalSource)?.DataContext is not Worm worm) return;
        var images = Dropped(e, ImageFormat, ".png", team.ImportImage);
        if (images.Count > 0) worm.Hat = images[0];
    }

    void ImageBin_Drop(object sender, DragEventArgs e) {
        if (!e.Data.GetDataPresent(ImageFormat)) Dropped(e, ImageFormat, ".png", team.ImportImage);
    }

    void VoiceBin_Drop(object sender, DragEventArgs e) {
        if (!e.Data.GetDataPresent(ClipFormat)) Dropped(e, ClipFormat, ".wav", team.ImportClip);
    }

    static T? Under<T>(object source) where T : DependencyObject {
        var at = source as DependencyObject;
        while (at != null && at is not T) at = at is Visual ? VisualTreeHelper.GetParent(at) : LogicalTreeHelper.GetParent(at);
        return at as T;
    }

    void Bin_Down(object sender, MouseButtonEventArgs e) => down = e.GetPosition(null);

    bool Dragging(MouseEventArgs e) {
        if (e.LeftButton != MouseButtonState.Pressed || Under<ListBoxItem>(e.OriginalSource) == null) return false;
        var moved = e.GetPosition(null) - down;
        return Math.Abs(moved.X) > 5 || Math.Abs(moved.Y) > 5;
    }

    void VoiceBin_Move(object sender, MouseEventArgs e) {
        if (!Dragging(e)) return;
        var clips = VoiceBin.SelectedItems.Cast<string>().ToArray();
        if (clips.Length > 0) DragDrop.DoDragDrop(VoiceBin, new DataObject(ClipFormat, clips), DragDropEffects.Copy);
    }

    void ImageBin_Move(object sender, MouseEventArgs e) {
        if (!Dragging(e) || Under<ListBoxItem>(e.OriginalSource)?.DataContext is not ImageItem image) return;
        DragDrop.DoDragDrop(ImageBin, new DataObject(ImageFormat, new[] { image.Name }), DragDropEffects.Copy);
    }

    void Play(string clip) {
        try {
            player.Stop();
            player.Stream = new MemoryStream(AtVolume(File.ReadAllBytes(team.ClipPath(clip)), Gain(Volume.Value / 100)));
            player.Play();
        }
        catch (Exception error) { Status.Text = $"Could not play {clip}: {error.Message}"; }
    }

    //Half the slider sounds half as loud: loudness halves every 10 dB, so the samples are scaled by the level to the power 1.66.
    static double Gain(double level) => Math.Pow(Math.Clamp(level, 0, 1), 1.66);

    //A WAV file's bytes with its samples scaled; anything but 8 or 16 bit PCM is given back as it is.
    static byte[] AtVolume(byte[] wav, double volume) {
        if (wav.Length < 12 || wav[0] != 'R' || wav[8] != 'W') return wav;
        int bits = 0;
        for (int at = 12; at + 8 <= wav.Length;) {
            string id = System.Text.Encoding.ASCII.GetString(wav, at, 4);
            int size = BitConverter.ToInt32(wav, at + 4), body = at + 8;
            if (size < 0 || body + size > wav.Length) size = wav.Length - body;
            if (id == "fmt " && size >= 16) bits = BitConverter.ToUInt16(wav, body) == 1 ? BitConverter.ToUInt16(wav, body + 14) : 0;
            if (id == "data") {
                if (bits == 16)
                    for (int i = body; i + 1 < body + size; i += 2) {
                        short sample = (short)(BitConverter.ToInt16(wav, i) * volume);
                        wav[i] = (byte)sample;
                        wav[i + 1] = (byte)(sample >> 8);
                    }
                else if (bits == 8)
                    for (int i = body; i < body + size; ++i) wav[i] = (byte)((wav[i] - 128) * volume + 128);
                break;
            }
            at = body + size + (size & 1);
        }
        return wav;
    }

    void Volume_Changed(object sender, RoutedPropertyChangedEventArgs<double> e) {
        if (VolumeText != null) VolumeText.Text = $"{e.NewValue:0}%";
        if (!IsLoaded) return;
        volumeTimer.Stop();
        volumeTimer.Start();
    }

    void VoiceBin_DoubleClick(object sender, MouseButtonEventArgs e) { if (VoiceBin.SelectedItem is string clip) Play(clip); }
    void Chip_Play(object sender, RoutedEventArgs e) { if ((sender as FrameworkElement)?.DataContext is ClipRef clip) Play(clip.Name); }
    void Chip_Remove(object sender, RoutedEventArgs e) { if ((sender as FrameworkElement)?.DataContext is ClipRef clip) clip.Slot.Clips.Remove(clip); }

    void VoiceBin_KeyDown(object sender, KeyEventArgs e) {
        var clips = VoiceBin.SelectedItems.Cast<string>().ToList();
        if (e.Key != Key.Delete || clips.Count == 0) return;
        if (MessageBox.Show(this, $"Delete {clips.Count} sound file(s) from the team and every line that uses them?", Title, MessageBoxButton.YesNo) != MessageBoxResult.Yes) return;
        player.Stop();
        foreach (string clip in clips)
            try { team.DeleteClip(clip); }
            catch (Exception error) { Status.Text = $"Could not delete {clip}: {error.Message}"; }
    }

    void ImageBin_KeyDown(object sender, KeyEventArgs e) {
        if (e.Key != Key.Delete || ImageBin.SelectedItem is not ImageItem image) return;
        if (MessageBox.Show(this, $"Delete {image.Name}.png from the team and take it off its worms?", Title, MessageBoxButton.YesNo) != MessageBoxResult.Yes) return;
        try { team.DeleteImage(image.Name); }
        catch (Exception error) { Status.Text = $"Could not delete {image.Name}: {error.Message}"; }
    }
}
