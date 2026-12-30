using System.Collections.ObjectModel;
using System.ComponentModel;
using System.IO;
using System.Runtime.CompilerServices;
using System.Text.Encodings.Web;
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Windows.Media;
using System.Windows.Media.Imaging;

namespace TeamBuilder;

public class Notifier : INotifyPropertyChanged {
    public event PropertyChangedEventHandler? PropertyChanged;
    protected void Raise([CallerMemberName] string? name = null) => PropertyChanged?.Invoke(this, new PropertyChangedEventArgs(name));
}

//One sound in a line's list.
public record ClipRef(string Name, LineSlot Slot);

//One voice line (or group of lines) and the sounds picked from when it is spoken.
public class LineSlot : Notifier {
    readonly Team team;
    public string Key { get; }
    public ObservableCollection<ClipRef> Clips { get; } = new();
    public bool IsEmpty => Clips.Count == 0;

    public LineSlot(Team team, string key) {
        this.team = team;
        Key = key;
        Clips.CollectionChanged += (_, _) => { Raise(nameof(IsEmpty)); team.Touch(); };
    }

    public void Add(string clip) {
        if (!Clips.Any(c => c.Name.Equals(clip, StringComparison.OrdinalIgnoreCase))) Clips.Add(new ClipRef(clip, this));
    }

    public void Remove(string clip) {
        foreach (var found in Clips.Where(c => c.Name.Equals(clip, StringComparison.OrdinalIgnoreCase)).ToList()) Clips.Remove(found);
    }
}

//A team's or a worm's voice: an optional bank and a list of sounds per line.
public class VoiceSet : Notifier {
    //Line names as the game knows them, the most used first; jump, ow and oof are groups of lines.
    public static readonly string[] Keys = {
        "jump", "ow", "oof", "ouch", "fire", "watch this", "hello", "yes sir", "come on then", "ill get you", "just you wait",
        "youll regret that", "revenge", "bye bye", "nooo", "oh dear", "oops", "uh oh", "what the", "missed", "laugh", "amazing",
        "brilliant", "excellent", "perfect", "boring", "bummer", "stupid", "coward", "traitor", "oi nutter", "leave me alone",
        "go away", "run away", "take cover", "incoming", "hurry", "orders", "collect", "drop", "grenade", "kamikaze", "bungee",
        "dragon punch", "fireball", "fatality", "first blood", "flawless", "victory",
    };

    readonly Team team;
    string bank = "";
    public ObservableCollection<LineSlot> Lines { get; } = new();
    public string Bank { get => bank; set { bank = value.Trim(); Raise(); team.Touch(); } }

    public VoiceSet(Team team) {
        this.team = team;
        foreach (var key in Keys) Lines.Add(new LineSlot(team, key));
    }

    //The game compares line names without case, spaces or hyphens.
    static string Plain(string key) {
        var plain = new string(key.ToLowerInvariant().Where(c => c != ' ' && c != '-' && c != '_').ToArray());
        return plain switch { "ooff" => "oof", "ohdeer" => "ohdear", "takeover" => "takecover", _ => plain };
    }

    LineSlot SlotFor(string key) {
        var slot = Lines.FirstOrDefault(l => Plain(l.Key) == Plain(key));
        if (slot == null) Lines.Add(slot = new LineSlot(team, key));
        return slot;
    }

    static string ClipName(string file) {
        file = file.Replace('\\', '/');
        return file.EndsWith(".wav", StringComparison.OrdinalIgnoreCase) ? file[..^4] : file;
    }

    public void Read(JsonNode? node) {
        if (node is JsonValue value && value.TryGetValue(out string? name)) bank = name ?? "";
        if (node is not JsonObject members) return;
        foreach (var (key, item) in members) {
            if (key.StartsWith("fallback_")) continue;
            if (key == "bank") { bank = item?.ToString() ?? ""; continue; }
            var slot = SlotFor(key);
            if (item is JsonArray files) foreach (var file in files) { if (file != null) slot.Add(ClipName(file.ToString())); }
            else if (item != null) slot.Add(ClipName(item.ToString()));
        }
    }

    public JsonNode? Write() {
        var used = Lines.Where(l => !l.IsEmpty).ToList();
        if (used.Count == 0) return bank.Length > 0 ? JsonValue.Create(bank) : null;
        var members = new JsonObject();
        if (bank.Length > 0) members["bank"] = bank;
        foreach (var line in used) members[line.Key] = new JsonArray(line.Clips.Select(c => (JsonNode)JsonValue.Create(c.Name)!).ToArray());
        return members;
    }

    public void RemoveClip(string clip) {
        foreach (var line in Lines) line.Remove(clip);
    }
}

public class Worm : Notifier {
    public const int NameLength = 16;
    readonly Team team;
    string name = "", hat = "";
    double headSize = 1;
    int intel = Team.StatDefault, str = Team.StatDefault, agi = Team.StatDefault;
    bool teamVoice = true;

    //The roster entry as read, so members this app does not know are kept.
    public JsonObject Node { get; }
    public VoiceSet Voice { get; }

    public Worm(Team team, JsonObject? node = null) {
        this.team = team;
        Node = node ?? new JsonObject();
        Voice = new VoiceSet(team);
    }

    public string Name { get => name; set { name = value.Length > NameLength ? value[..NameLength] : value; Raise(); team.Touch(); } }
    public string Hat { get => hat; set { hat = value; Raise(); Raise(nameof(HatImage)); Raise(nameof(Preview)); Raise(nameof(HatLabel)); team.Touch(); } }
    public ImageSource? Preview => WormPreview.Render(HatImage, headSize);
    public ImageSource? HatImage => team.LoadImage(hat);
    public string HatLabel => hat.Length > 0 ? hat : "drop an image here";
    public double HeadSize { get => headSize; set { headSize = Math.Round(value, 2); Raise(); Raise(nameof(Preview)); team.Touch(); } }
    public bool FallbackToTeamVoice { get => teamVoice; set { teamVoice = value; Raise(); team.Touch(); } }
    public int Int { get => intel; set => SetStat(ref intel, value, nameof(Int)); }
    public int Str { get => str; set => SetStat(ref str, value, nameof(Str)); }
    public int Agi { get => agi; set => SetStat(ref agi, value, nameof(Agi)); }
    public int Points => intel + str + agi;
    public string Summary => $"int {intel}  str {str}  agi {agi}";

    //A stat only goes up as far as the roster has points left.
    void SetStat(ref int stat, int value, string property) {
        value = Math.Clamp(value, 0, 100);
        if (!team.Loading) value = Math.Min(value, stat + Math.Max(0, team.Remaining));
        stat = value;
        Raise(property);
        Raise(nameof(Summary));
        team.StatsChanged();
    }

    public void Read() {
        name = Node["name"]?.ToString() ?? "";
        hat = Node["hat"]?.ToString() ?? "";
        headSize = Number(Node["head_size"], 1);
        var stats = Node["stats"] as JsonObject;
        intel = (int)Number(stats?["int"], Team.StatDefault);
        str = (int)Number(stats?["str"], Team.StatDefault);
        agi = (int)Number(stats?["agi"], Team.StatDefault);
        teamVoice = Team.Flag(Node, "fallback_to_team_voice");
        Voice.Read(Node["voice"]);
    }

    public void Write() {
        Node["name"] = name;
        Team.Put(Node, "hat", hat.Length > 0 ? JsonValue.Create(hat) : null);
        Node["head_size"] = headSize;
        Node["stats"] = new JsonObject { ["int"] = intel, ["str"] = str, ["agi"] = agi };
        Team.Put(Node, "voice", Voice.Write());
        Node["fallback_to_team_voice"] = teamVoice;
    }

    public void HatFileChanged() { Raise(nameof(HatImage)); Raise(nameof(Preview)); }

    static double Number(JsonNode? node, double fallback) {
        try { return node?.GetValue<double>() ?? fallback; } catch { return fallback; }
    }
}

//The hat as the game draws it on a standing worm, when the worm's picture sits in the preview folder beside the exe (gen_preview.py).
public static class WormPreview {
    //The game draws a hat as a square with the head 0.4 of its width.
    const double HeadShare = 0.4, View = 48, Margin = 4;
    static BitmapSource? worm;
    static double x, y, radius, tilt;
    static bool tried;

    public static bool Available { get { Load(); return worm != null; } }

    static void Load() {
        if (tried) return;
        tried = true;
        try {
            string dir = Path.Combine(AppContext.BaseDirectory, "preview");
            var place = JsonNode.Parse(File.ReadAllText(Path.Combine(dir, "worm.json")))!;
            x = place["x"]!.GetValue<double>();
            y = place["y"]!.GetValue<double>();
            radius = place["radius"]!.GetValue<double>();
            tilt = place["tilt"]!.GetValue<double>();
            var bitmap = new BitmapImage();
            bitmap.BeginInit();
            bitmap.CacheOption = BitmapCacheOption.OnLoad;
            bitmap.UriSource = new Uri(Path.Combine(dir, "worm.png"));
            bitmap.EndInit();
            bitmap.Freeze();
            worm = bitmap;
        }
        catch { worm = null; }
    }

    //One picture pixel is one world pixel, as in the game; without the worm's picture the hat alone is given back.
    public static ImageSource? Render(ImageSource? hat, double headSize) {
        Load();
        if (worm == null) return hat;
        double half = radius / HeadShare * headSize;
        int side = (int)Math.Ceiling(Math.Max(View, half * 2 + Margin * 2));
        double left = Math.Round(side / 2.0 - x), top = Math.Round(side / 2.0 - y);
        var visual = new System.Windows.Media.DrawingVisual();
        RenderOptions.SetBitmapScalingMode(visual, BitmapScalingMode.HighQuality);
        using (var draw = visual.RenderOpen()) {
            draw.PushTransform(new TranslateTransform(left, top));
            draw.DrawImage(worm, new System.Windows.Rect(0, 0, worm.PixelWidth, worm.PixelHeight));
            if (hat != null) {
                draw.PushTransform(new RotateTransform(tilt, x, y));
                draw.DrawImage(hat, new System.Windows.Rect(x - half, y - half, half * 2, half * 2));
            }
        }
        var picture = new RenderTargetBitmap(side, side, 96, 96, PixelFormats.Pbgra32);
        picture.Render(visual);
        picture.Freeze();
        return picture;
    }
}

public record ImageItem(string Name, ImageSource? Source);

public class Team : Notifier {
    public const int StatDefault = 60, PointsPerWorm = 180, MaxWorms = 8, NameLength = 16;
    static readonly JsonSerializerOptions Pretty = new() { WriteIndented = true, Encoder = JavaScriptEncoder.UnsafeRelaxedJsonEscaping };
    static readonly JsonDocumentOptions Loose = new() { CommentHandling = JsonCommentHandling.Skip, AllowTrailingCommas = true };

    string name = "", author = "";
    int cpu;
    bool gameVoice;
    JsonObject teamNode = new(), rosterNode = new();

    public string Folder { get; private set; } = "";
    public bool Loading { get; private set; }
    public event Action? Changed;
    public ObservableCollection<Worm> Worms { get; } = new();
    public ObservableCollection<string> Clips { get; } = new();
    public ObservableCollection<ImageItem> Images { get; } = new();
    public VoiceSet Voice { get; private set; }

    public Team() {
        Voice = new VoiceSet(this);
        Worms.CollectionChanged += (_, _) => StatsChanged();
    }

    public string Name { get => name; set { name = value.Length > NameLength ? value[..NameLength] : value; Raise(); Touch(); } }
    public string Author { get => author; set { author = value; Raise(); Touch(); } }
    public int Cpu { get => cpu; set { cpu = Math.Clamp(value, 0, 5); Raise(); Touch(); } }
    public bool FallbackToGameVoice { get => gameVoice; set { gameVoice = value; Raise(); Touch(); } }

    public int Budget => PointsPerWorm * Worms.Count;
    public int Remaining => Budget - Worms.Sum(w => w.Points);
    public string BudgetText => Remaining >= 0
        ? $"{Remaining} of {Budget} stat points left"
        : $"{-Remaining} stat points over {Budget}: lower some stats";
    public bool OverBudget => Remaining < 0;

    public string HatDir => Path.Combine(Folder, "assets", "hats");
    //Sounds sit in assets\voices; a team made by hand with assets\voice keeps that folder.
    public string VoiceDir {
        get {
            string plural = Path.Combine(Folder, "assets", "voices"), single = Path.Combine(Folder, "assets", "voice");
            return !Directory.Exists(plural) && Directory.Exists(single) ? single : plural;
        }
    }

    public void Touch() { if (!Loading) Changed?.Invoke(); }

    public void StatsChanged() {
        Raise(nameof(Remaining));
        Raise(nameof(BudgetText));
        Raise(nameof(OverBudget));
        Touch();
    }

    public static bool Flag(JsonObject node, string name) {
        var value = node[name] ?? (node["voice"] as JsonObject)?[name];
        try { return value?.GetValue<bool>() ?? false; } catch { return false; }
    }

    public static void Put(JsonObject node, string name, JsonNode? value) {
        if (value == null) node.Remove(name);
        else node[name] = value;
    }

    static JsonObject ReadObject(string path) {
        if (!File.Exists(path)) return new JsonObject();
        return JsonNode.Parse(File.ReadAllText(path), null, Loose) as JsonObject ?? new JsonObject();
    }

    public void Load(string folder) {
        Loading = true;
        try {
            Folder = folder;
            teamNode = ReadObject(Path.Combine(folder, "team.json"));
            rosterNode = ReadObject(Path.Combine(folder, "roster.json"));
            string fallback = new DirectoryInfo(folder).Name;
            Name = teamNode["name"]?.ToString() ?? fallback;
            Author = teamNode["author"]?.ToString() ?? "";
            try { Cpu = teamNode["cpu"]?.GetValue<int>() ?? 0; } catch { Cpu = 0; }
            FallbackToGameVoice = Flag(teamNode, "fallback_to_game_voice");
            Voice = new VoiceSet(this);
            Voice.Read(teamNode["voice"]);
            Raise(nameof(Voice));
            Worms.Clear();
            if (rosterNode["worms"] is JsonArray entries)
                foreach (var entry in entries.OfType<JsonObject>().Take(MaxWorms)) {
                    var worm = new Worm(this, (JsonObject)entry.DeepClone());
                    worm.Read();
                    Worms.Add(worm);
                }
            RefreshBins();
        }
        finally { Loading = false; }
        StatsChanged();
    }

    public void Save() {
        Directory.CreateDirectory(Folder);
        teamNode["format"] ??= 1;
        teamNode["name"] = name;
        teamNode["author"] = author;
        Put(teamNode, "cpu", cpu > 0 ? JsonValue.Create(cpu) : null);
        Put(teamNode, "voice", Voice.Write());
        teamNode["fallback_to_game_voice"] = gameVoice;
        var entries = new JsonArray();
        foreach (var worm in Worms) {
            worm.Write();
            entries.Add(worm.Node.DeepClone());
        }
        rosterNode["worms"] = entries;
        File.WriteAllText(Path.Combine(Folder, "team.json"), teamNode.ToJsonString(Pretty));
        File.WriteAllText(Path.Combine(Folder, "roster.json"), rosterNode.ToJsonString(Pretty));
    }

    public Worm? AddWorm() {
        if (Worms.Count >= MaxWorms) return null;
        var worm = new Worm(this);
        Loading = true;
        worm.Name = $"Worm {Worms.Count + 1}";
        Loading = false;
        Worms.Add(worm);
        return worm;
    }

    public void RefreshBins() {
        Clips.Clear();
        if (Directory.Exists(VoiceDir))
            foreach (var file in Directory.EnumerateFiles(VoiceDir, "*.wav", SearchOption.AllDirectories).OrderBy(f => f, StringComparer.OrdinalIgnoreCase))
                Clips.Add(Path.ChangeExtension(Path.GetRelativePath(VoiceDir, file), null).Replace('\\', '/'));
        Images.Clear();
        if (Directory.Exists(HatDir))
            foreach (var file in Directory.EnumerateFiles(HatDir, "*.png").OrderBy(f => f, StringComparer.OrdinalIgnoreCase)) {
                string image = Path.GetFileNameWithoutExtension(file);
                Images.Add(new ImageItem(image, LoadImage(image)));
            }
    }

    public ImageSource? LoadImage(string image) {
        if (image.Length == 0 || Folder.Length == 0) return null;
        string path = Path.Combine(HatDir, image + ".png");
        if (!File.Exists(path)) return null;
        try {
            var bitmap = new BitmapImage();
            bitmap.BeginInit();
            bitmap.CacheOption = BitmapCacheOption.OnLoad;
            bitmap.CreateOptions = BitmapCreateOptions.IgnoreImageCache;
            bitmap.UriSource = new Uri(path);
            bitmap.EndInit();
            bitmap.Freeze();
            return bitmap;
        }
        catch { return null; }
    }

    //Copies a file into the team and gives the name it has there.
    static string Import(string source, string dir) {
        Directory.CreateDirectory(dir);
        string target = Path.Combine(dir, Path.GetFileName(source));
        if (!Path.GetFullPath(source).Equals(Path.GetFullPath(target), StringComparison.OrdinalIgnoreCase)) File.Copy(source, target, true);
        return Path.GetFileNameWithoutExtension(target);
    }

    public string ImportClip(string source) {
        string clip = Import(source, VoiceDir);
        if (!Clips.Contains(clip, StringComparer.OrdinalIgnoreCase)) Clips.Add(clip);
        return clip;
    }

    public string ImportImage(string source) {
        string image = Import(source, HatDir);
        var item = new ImageItem(image, LoadImage(image));
        int at = Images.ToList().FindIndex(i => i.Name.Equals(image, StringComparison.OrdinalIgnoreCase));
        if (at >= 0) Images[at] = item;
        else Images.Add(item);
        foreach (var worm in Worms.Where(w => w.Hat.Equals(image, StringComparison.OrdinalIgnoreCase))) worm.HatFileChanged();
        return image;
    }

    public string ClipPath(string clip) => Path.Combine(VoiceDir, clip.Replace('/', '\\') + ".wav");

    public void DeleteClip(string clip) {
        if (File.Exists(ClipPath(clip))) File.Delete(ClipPath(clip));
        Clips.Remove(clip);
        Voice.RemoveClip(clip);
        foreach (var worm in Worms) worm.Voice.RemoveClip(clip);
    }

    public void DeleteImage(string image) {
        string path = Path.Combine(HatDir, image + ".png");
        if (File.Exists(path)) File.Delete(path);
        foreach (var item in Images.Where(i => i.Name == image).ToList()) Images.Remove(item);
        foreach (var worm in Worms.Where(w => w.Hat.Equals(image, StringComparison.OrdinalIgnoreCase))) worm.Hat = "";
    }
}
