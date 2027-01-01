#include <cstdlib>
// hle_audio.cpp - the audio folio: instruments, knobs, samples, attachments,
// envelopes and cues, on top of the host audio engine (tdort/audio.h).
//
// Vector numbers are the ones the SDK's audio link library uses; tag values
// follow the SDK's numbering (AF_TAG_* = 10 + n).
#include "hle_os.h"
#include "tdort/audio.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <cctype>
#include <fstream>
#include <sstream>
#include <iterator>

namespace tdort {

using namespace abi;

namespace {
enum : uint32_t {
    kAfAmplitude = 10, kAfRate = 11, kAfName = 12, kAfPitch = 14, kAfVelocity = 15, kAfTemplate = 16,
    kAfInstrument = 17, kAfWidth = 22, kAfChannels = 23, kAfFrames = 24, kAfBaseNote = 25, kAfDetune = 26,
    kAfSustainBegin = 31, kAfSustainEnd = 32, kAfReleaseBegin = 33, kAfReleaseEnd = 34, kAfNumBytes = 35,
    kAfAddress = 36, kAfSample = 37, kAfPriority = 39, kAfSetFlags = 40, kAfClearFlags = 41, kAfFrequency = 42, kAfEnvelope = 43,
    kAfHookName = 44, kAfStartAt = 45, kAfSampleRate = 46, kAfCompressionRatio = 47, kAfCompressionType = 48,
    kAfNumBits = 49, kAfBaseFreq = 51, kAfDataOffset = 55, kAfDataSize = 56, kAfCurrent = 59, kAfStatus = 60,
    kAfImageAddress = 63, kAfImageLength = 64, kAfLeaveInPlace = 65,
};
constexpr uint32_t kFourccSdx2 = 0x53445832u, kFourccAdp4 = 0x41445034u;   // 'SDX2', 'ADP4'

uint32_t be32(const uint8_t* p) { return uint32_t(p[0]) << 24 | uint32_t(p[1]) << 16 | uint32_t(p[2]) << 8 | p[3]; }
uint16_t be16(const uint8_t* p) { return uint16_t(p[0] << 8 | p[1]); }

double ieee_extended(const uint8_t* p) {
    const int exp = ((p[0] & 0x7F) << 8) | p[1];
    uint64_t mant = 0;
    for (int i = 0; i < 8; ++i) mant = (mant << 8) | p[2 + i];
    if (!exp && !mant) return 0;
    const double v = std::ldexp(double(mant), exp - 16383 - 63);
    return (p[0] & 0x80) ? -v : v;
}
} // namespace

// Parse an AIFF / AIFC sound file. Fills format, loops and the sound data's
// position within the file.
bool Portfolio::parse_aiff(const uint8_t* d, size_t n, Audio::Sample& s, size_t& data_off, size_t& data_len,
                           std::string& why) {
    if (n < 12 || be32(d) != 0x464F524Du /*FORM*/) { why = "not an AIFF file"; return false; }
    const uint32_t form = be32(d + 8);
    if (form != 0x41494646u /*AIFF*/ && form != 0x41494643u /*AIFC*/) { why = "not an AIFF file"; return false; }
    std::map<uint16_t, uint32_t> marks;
    int sus[3] = {0, 0, 0}, rel[3] = {0, 0, 0};
    bool comm = false;
    data_off = data_len = 0;
    for (size_t p = 12; p + 8 <= n;) {
        const uint32_t id = be32(d + p), len = be32(d + p + 4);
        const uint8_t* c = d + p + 8;
        const size_t avail = std::min<size_t>(len, n - p - 8);
        if (id == 0x434F4D4Du /*COMM*/ && avail >= 18) {
            s.channels = be16(c);
            s.frames = be32(c + 2);
            s.bits = be16(c + 6);
            s.rate = ieee_extended(c + 8);
            s.codec = Audio::Codec::Pcm;
            if (form == 0x41494643u && avail >= 22) {
                const uint32_t comp = be32(c + 18);
                if (comp == kFourccSdx2) s.codec = Audio::Codec::Sdx2;
                else if (comp == kFourccAdp4) s.codec = Audio::Codec::Adp4;
            }
            s.ratio = s.codec == Audio::Codec::Sdx2 ? 2 : s.codec == Audio::Codec::Adp4 ? 4 : 1;
            comm = true;
        } else if (id == 0x53534E44u /*SSND*/ && avail >= 8) {
            data_off = p + 8 + 8 + be32(c);
            data_len = avail - 8 - be32(c);
        } else if (id == 0x4D41524Bu /*MARK*/ && avail >= 2) {
            const uint16_t count = be16(c);
            size_t q = 2;
            for (uint16_t i = 0; i < count && q + 7 <= avail; ++i) {
                marks[be16(c + q)] = be32(c + q + 2);
                const size_t slen = c[q + 6];
                q += 6 + ((1 + slen + 1) & ~size_t(1));
            }
        } else if (id == 0x494E5354u /*INST*/ && avail >= 20) {
            s.base_note = c[0];
            s.detune = int8_t(c[1]);
            sus[0] = be16(c + 8);  sus[1] = be16(c + 10); sus[2] = be16(c + 12);
            rel[0] = be16(c + 14); rel[1] = be16(c + 16); rel[2] = be16(c + 18);
        }
        p += 8 + ((len + 1) & ~1u);
    }
    if (!comm || !data_off) { why = "AIFF file without sound data"; return false; }
    if (sus[0] && marks.count(uint16_t(sus[1])) && marks.count(uint16_t(sus[2]))) {
        s.sus_begin = marks[uint16_t(sus[1])]; s.sus_end = marks[uint16_t(sus[2])];
    }
    if (rel[0] && marks.count(uint16_t(rel[1])) && marks.count(uint16_t(rel[2]))) {
        s.rel_begin = marks[uint16_t(rel[1])]; s.rel_end = marks[uint16_t(rel[2])];
    }
    // The audio folio plays what the SSND chunk holds. MegaRace's effects say
    // 0 frames in their COMM chunk, and none of them sounded.
    // TDORT_OLD_ZERO_FRAMES=1: 0 frames.
    static const bool old_zero = std::getenv("TDORT_OLD_ZERO_FRAMES") != nullptr;
    if (!s.frames && !old_zero) { s.bytes = uint32_t(data_len); s.recompute_frames(); }
    // Bytes the frames occupy (the SSND chunk may be padded).
    Audio::Sample t = s;
    const uint32_t ch = uint32_t(std::max(1, s.channels));
    uint64_t need = s.codec == Audio::Codec::Sdx2 ? uint64_t(s.frames) * ch
                  : s.codec == Audio::Codec::Adp4 ? (uint64_t(s.frames) * ch + 1) / 2
                  : uint64_t(s.frames) * ch * uint32_t(std::max(1, s.bits / 8));
    data_len = size_t(std::min<uint64_t>(need, data_len));
    s.bytes = uint32_t(data_len);
    (void)t;
    return true;
}

int32_t Portfolio::audio_new(uint8_t type, const std::string& name) {
    const int32_t n = new_item(ItemKind::Generic, kSubsysAudio, type, 64, name).num;
    static const bool log_items = std::getenv("TDORT_LOG_AUDIO_ITEMS") != nullptr;
    if (log_items) rt.log("audio item %d: type %u \"%s\" (task %d)", n, type, name.c_str(), cur().item);
    return n;
}

// vpp4.dsp's lookup tables, from the game's own copy of the file: its DINI
// chunk holds { count, ?, resource, ? } + count words per table, and its
// DNMS chunk names the resources (UVQuantVals, YQuantVals, ...).
void Portfolio::load_vpp_tables(int32_t ins, const std::string& name) {
    std::string host, norm; bool dir = false;
    const std::string tries[] = {name, "$audio/dsp/" + name, "/remote/System/Audio/dsp/" + name};
    std::vector<uint8_t> f;
    for (const auto& t : tries) {
        if (!resolve(t, host, norm, dir) || dir) continue;
        FILE* fp = std::fopen(host.c_str(), "rb");
        if (!fp) continue;
        uint8_t b[4096]; size_t n = std::fread(b, 1, sizeof b, fp); std::fclose(fp);
        f.assign(b, b + n);
        break;
    }
    if (f.empty()) return;
    auto be = [&](size_t o) { return o + 4 <= f.size() ? load_be32(&f[o]) : 0u; };
    std::vector<std::string> names;
    size_t dini = 0, dini_len = 0;
    for (size_t o = 0; o + 8 <= f.size();) {
        const uint32_t id = be(o), len = be(o + 4);
        if (id == 0x464F524Du) { o += 12; continue; }            // FORM: step into it
        if (id == 0x444E4D53u)                                   // DNMS
            for (size_t k = o + 8; k < o + 8 + len && k < f.size();) {
                std::string sname;
                while (k < f.size() && f[k]) sname += char(f[k++]);
                ++k;
                if (!sname.empty()) names.push_back(sname);
            }
        if (id == 0x44494E49u) { dini = o + 8; dini_len = len; }   // DINI
        o += 8 + len + (len & 1);
    }
    uint16_t uv[16], y[16];
    bool got_uv = false, got_y = false;
    for (size_t o = dini; dini && o + 16 <= dini + dini_len;) {
        const uint32_t count = be(o), rsc = be(o + 8);
        if (count == 0 || count > 256) break;
        const std::string rn = rsc < names.size() ? names[rsc] : "";
        if (count == 16 && (rn == "UVQuantVals" || rn == "YQuantVals")) {
            uint16_t* t = rn == "YQuantVals" ? y : uv;
            for (int k = 0; k < 16; ++k) t[k] = uint16_t(be(o + 16 + 4 * size_t(k)));
            (rn == "YQuantVals" ? got_y : got_uv) = true;
        }
        o += 16 + 4 * size_t(count);
    }
    if (got_uv && got_y) {
        rt.audio->set_vpp_tables(ins, uv, y);
        rt.log("vpp: tables from %s", host.c_str());
    }
}

// The usual adpcmduck22s.dsp (Gex, and the copy on most discs) has an
// Amplitude knob and plays at half level. Quarantine's disc carries another
// build of it, without that knob, that plays at half of that again: its intro
// film was a steady 6.0 dB too loud in every band below 6 kHz. The disc's own
// file tells which it is. TDORT_OLD_DUCK_BUILD=1: both at half level.
void Portfolio::set_duck_level(int32_t ins, const std::string& name) {
    static const bool old = std::getenv("TDORT_OLD_DUCK_BUILD") != nullptr;
    Audio::Instrument* ai = rt.audio->instrument(ins);
    if (old || !ai) return;
    std::string host, norm; bool dir = false;
    for (const std::string& t : {name, "$audio/dsp/" + name, "/remote/System/Audio/dsp/" + name}) {
        if (!resolve(t, host, norm, dir) || dir) continue;
        std::ifstream f(host, std::ios::binary);
        const std::string d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (d.compare(0, 4, "FORM") != 0 || d.find("DNMS") == std::string::npos) continue;
        if (d.find("Amplitude") == std::string::npos) {
            ai->duck_level = 0.25f;
            rt.log("%s: the build without an Amplitude knob, a quarter level", name.c_str());
        }
        return;
    }
}

// Whether an instrument's DSP program has a port or knob of this name (any
// case, as the folio compares them; `port` becomes the program's spelling).
// The names are in the disc's own .dsp file; without one, any name will do.
bool Portfolio::dsp_port(int32_t ins, std::string& port) {
    auto t = ins_template_.find(ins);
    auto n = t == ins_template_.end() ? templates_.end() : templates_.find(t->second);
    if (n == templates_.end()) return true;
    const std::string& name = n->second;
    auto known = dsp_names_.find(name);
    if (known == dsp_names_.end()) {
        known = dsp_names_.emplace(name, std::vector<std::string>()).first;
        std::string host, norm; bool dir = false;
        for (const std::string& p : {name, "$audio/dsp/" + name, "/remote/System/Audio/dsp/" + name}) {
            if (!resolve(p, host, norm, dir) || dir) continue;
            std::ifstream f(host, std::ios::binary);
            const std::string d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            const size_t at = d.find("DNMS");
            // a patch of several programs has a list for each: not read
            if (d.compare(0, 4, "FORM") != 0 || at == std::string::npos || at + 8 > d.size() || d.find("DNMS", at + 4) != std::string::npos) continue;
            size_t len = 0;
            for (int k = 0; k < 4; ++k) len = len << 8 | uint8_t(d[at + 4 + size_t(k)]);
            std::istringstream names(d.substr(at + 8, std::min(len, d.size() - at - 8)));
            for (std::string s; std::getline(names, s, '\0');) if (!s.empty()) known->second.push_back(s);
            break;
        }
    }
    if (known->second.empty()) return true;
    for (const std::string& s : known->second)
        if (s.size() == port.size() && std::equal(s.begin(), s.end(), port.begin(), [](char a, char b) { return std::tolower(uint8_t(a)) == std::tolower(uint8_t(b)); })) { port = s; return true; }
    return false;
}

int32_t Portfolio::audio_instrument(int32_t tmpl, uint32_t pri) {
    auto it = templates_.find(tmpl);
    if (it == templates_.end()) return kErrAudioBadItem;
    const int32_t ins = audio_new(kAuInstrument, it->second);
    if (voice_frame_ == frame_no_) ++voices_made_;
    rt.audio->add_instrument(ins, it->second);
    if (auto tp = template_patch_.find(tmpl); tp != template_patch_.end()) rt.audio->set_patch(ins, tp->second);
    if (Audio::Instrument* ai = rt.audio->instrument(ins); ai && ai->vpp) load_vpp_tables(ins, it->second);
    if (Audio::Instrument* ai = rt.audio->instrument(ins); ai && ai->data_duck) set_duck_level(ins, it->second);
    ins_template_[ins] = tmpl;
    if (HleItem* it = item(ins)) w8(it->addr + node::Priority, uint8_t(pri));
    // Samples and envelopes attached to the template come with each instrument.
    if (auto ta = template_attach_.find(tmpl); ta != template_attach_.end())
        for (const TemplateAttach& a : ta->second)
            attach(ins, a.sample, a.envelope, a.fifo, a.flags, a.start_at);
    return ins;
}

// ScavengeInstrument(template, highest priority, highest activity): the
// template's instrument that is best taken over for a new note, by lowest
// activity (abandoned, stopped, released, started) and priority, then by
// earliest start; 0 when none is within the limits. It is only named, never
// made or stopped. The music library looks for the note it had given that
// instrument: handed a new one instead, Dragon Tycoon Edge's MIDI player
// printed "Could not find scavenged instrument!" and its music stopped once
// its few notes were in use. TDORT_OLD_SCAVENGE=1: a new instrument.
int32_t Portfolio::scavenge_instrument(int32_t tmpl, uint32_t max_pri, uint32_t max_activity) {
    if (!templates_.count(tmpl)) return kErrAudioBadItem;
    int32_t best = 0;
    uint32_t pri = max_pri + 1, activity = max_activity + 1;
    uint64_t started = c.cycles;
    for (const auto& [ins, t] : ins_template_) {
        const Audio::Instrument* in = t == tmpl ? rt.audio->instrument(ins) : nullptr;
        const HleItem* it = in ? item(ins) : nullptr;
        if (!it) continue;
        const uint32_t p = r8(it->addr + node::Priority);
        const uint32_t s = abandoned_.count(ins) ? 0 : uint32_t(rt.audio->status(ins));
        if (p > pri || s > activity || p > max_pri || s > max_activity) continue;
        if (s < activity || p < pri || in->started < started) { best = ins; pri = p; activity = s; started = in->started; }
    }
    return best;
}

// Unloading an instrument takes more with it on the console than the one item:
// UnloadInsTemplate also unloads the samples and envelopes attached to the
// template and deletes the instruments made from it, and UnloadInstrument
// unloads the instrument's template too. MegaRace loads a 66 KB sound for
// every film, attaches it to a template and unloads only that;
// here each film left its sound behind until a film found no memory and was
// read over the program at address 0 ("jump outside RAM", ten films in).
// TDORT_OLD_UNLOAD=1: only the item itself, as before.
bool Portfolio::old_unload() {
    static const bool old = std::getenv("TDORT_OLD_UNLOAD") != nullptr;
    return old;
}

int32_t Portfolio::unload_template(int32_t tmpl) {
    if (!templates_.count(tmpl)) return kErrAudioBadItem;
    // Only the owner may delete the template: nothing goes before that is known.
    if (const HleItem* it = item(tmpl); it && !tasks_.empty() && it->owner_task && it->owner_task != cur().item)
        return game_delete_item(tmpl);
    if (const auto ta = template_attach_.find(tmpl); ta != template_attach_.end()) {
        const std::vector<TemplateAttach> list = ta->second;      // deleting changes the original
        for (const TemplateAttach& a : list) {
            // A sound in memory from the game's own functions has to go back
            // through them (see UnloadSample): left to the game.
            if (a.sample && !custom_sample_mem_.count(a.sample)) game_delete_item(a.sample);
            if (a.envelope) game_delete_item(a.envelope);
            if (item(a.item)) delete_item(a.item);
        }
    }
    std::vector<int32_t> made;
    for (const auto& [ins, t] : ins_template_) if (t == tmpl) made.push_back(ins);
    for (int32_t ins : made) if (item(ins)) delete_item(ins);
    return game_delete_item(tmpl);
}

// Loading an instrument reads its .dsp file from the disc (the system's
// audio folder): a file open and a sector, behind any reads already queued
// on the drive. Casper's film player loads the stereo decoder when the film's
// sound starts; in the Opera reference that read waits behind eight 128 KB
// stream reads, so the film starts 4.4 s after the screen goes black. Loaded
// at once, it started after 1.2 s. Called after the result is set.
// TDORT_OLD_INS_LOAD=1: instruments load at once, as before.
void Portfolio::ins_load_wait() {
    static const bool old_ins = std::getenv("TDORT_OLD_INS_LOAD") != nullptr;
    if (old_ins || int32_t(c.r[0]) <= 0) return;
    cd_open_cost();
    cd_load_wait(2048, "an instrument");
}

// A template made from a patch (a ".pch.ins" instrument file, built with the
// patch tools from the DSP's building blocks): its CRDC chunk describes the
// patch in words, and instruments made from it are played from that (see
// Audio::Patch). Shock Wave's engine, weapon and cockpit sounds are patches;
// they were silent instruments ("weapon and engine sounds missing", issue
// #13). TDORT_OLD_NO_PATCH=1: patches stay silent.
// An instrument made from an image in memory with no name given (Road Rash
// makes its race music's sampler.dsp and mixer8x2.dsp, and its guitar and
// bass patch, this way) was called "custom" and passed its input through, so
// the music's mixer never reached the output: the race music was silent. Its
// name is now taken from the image. TDORT_OLD_TEMPLATE_NAME=1: "custom".
static bool old_template_name() {
    static const bool v = std::getenv("TDORT_OLD_TEMPLATE_NAME") != nullptr;
    return v;
}

// The name an instrument image carries in its NAME chunk ("sampler.dsp",
// "mixer8x2.dsp", "Grng2_GtrBass_NoSamp.pch"), or "" if none.
static std::string image_name(const uint8_t* d, size_t n) {
    if (n < 12 || std::memcmp(d, "FORM", 4) != 0 || std::memcmp(d + 8, "3INS", 4) != 0) return "";
    for (size_t o = 12; o + 8 <= n;) {
        const uint32_t sz = be32(d + o + 4);
        if (sz > n - o - 8) break;
        if (std::memcmp(d + o, "NAME", 4) == 0) {
            std::string s(reinterpret_cast<const char*>(d + o + 8), sz);
            s.erase(std::find(s.begin(), s.end(), '\0'), s.end());
            return s;
        }
        o += 8 + sz + (sz & 1);
    }
    return "";
}

void Portfolio::note_patch(int32_t tmpl, const uint8_t* d, size_t n) {
    static const bool old = std::getenv("TDORT_OLD_NO_PATCH") != nullptr;
    if (old || tmpl <= 0 || n < 12 || std::memcmp(d, "FORM", 4) != 0 || std::memcmp(d + 8, "3INS", 4) != 0) return;
    for (size_t o = 12; o + 8 <= n;) {
        const uint32_t sz = be32(d + o + 4);
        if (sz > n - o - 8) break;
        // The text starts "patch <name>" after any line breaks.
        const std::string text(reinterpret_cast<const char*>(d + o + 8), sz);
        const size_t at = text.find_first_not_of("\r\n\t ");
        if (std::memcmp(d + o, "CRDC", 4) == 0 && at != std::string::npos && text.compare(at, 6, "patch ") == 0) {
            template_patch_[tmpl] = text;
            const size_t ne = text.find_first_of("\r\n\t #", at + 6);
            rt.log("instrument template %d is a patch (%s): %s", tmpl, templates_[tmpl].c_str(), text.substr(at + 6, ne == std::string::npos ? 40 : ne - at - 6).c_str());
            return;
        }
        o += 8 + sz + (sz & 1);
    }
}

void Portfolio::note_patch_file(int32_t tmpl, const std::string& path) {
    // A patch is known by its CRDC text, not its name: Blade Force's
    // helicopter is a patch saved as BladeData/Sounds/Copter.dsp, and read as
    // an unknown instrument it was silent. The system's own .dsp files carry
    // no patch text and are left as they are. TDORT_OLD_PATCH_FILES=1: only
    // ".pch" files are looked at, as before.
    static const bool old_files = std::getenv("TDORT_OLD_PATCH_FILES") != nullptr;
    if (tmpl <= 0) return;
    if (path.find(".pch") == std::string::npos) {
        if (old_files) return;
        std::string lp = path;
        for (char& ch : lp) ch = char(std::tolower(uint8_t(ch)));
        if (lp.size() < 4 || lp.compare(lp.size() - 4, 4, ".dsp") != 0) return;
        if (lp.find("system/audio") != std::string::npos) return;   // the system's own blocks
    }
    std::string host, norm; bool dir = false;
    if (!resolve(path, host, norm, dir) || dir) return;
    std::ifstream f(host, std::ios::binary);
    std::vector<uint8_t> file((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    note_patch(tmpl, file.data(), file.size());
}

int32_t Portfolio::audio_template(const std::string& name) {
    const int32_t t = audio_new(kAuTemplate, name);
    templates_[t] = name;
    return t;
}

void Portfolio::apply_sample_tags(Audio::Sample& s, uint32_t tags) {
    bool bytes_set = false, frames_set = false;
    each_tag(tags, [&](uint32_t t, uint32_t a) {
        switch (t) {
        case kAfAddress:       s.addr = a; break;
        case kAfNumBytes:      s.bytes = a; bytes_set = true; break;
        case kAfFrames:        s.frames = a; frames_set = true; break;
        case kAfChannels:      s.channels = int(std::max<uint32_t>(1, a)); break;
        case kAfWidth:         s.bits = int(a) * 8; break;
        case kAfNumBits:       s.bits = int(a); break;
        case kAfSampleRate:    s.rate = a / 65536.0; break;
        case kAfBaseNote:      s.base_note = int(a); break;
        case kAfDetune:        s.detune = int32_t(a); break;
        case kAfSustainBegin:  s.sus_begin = int32_t(a); break;
        case kAfSustainEnd:    s.sus_end = int32_t(a); break;
        case kAfReleaseBegin:  s.rel_begin = int32_t(a); break;
        case kAfReleaseEnd:    s.rel_end = int32_t(a); break;
        case kAfCompressionRatio: s.ratio = int(std::clamp<uint32_t>(a, 1, 16)); break;
        case kAfCompressionType:
            s.codec = a == kFourccSdx2 ? Audio::Codec::Sdx2 : a == kFourccAdp4 ? Audio::Codec::Adp4 : Audio::Codec::Pcm;
            break;
        default: break;
        }
    });
    if (bytes_set && !frames_set) s.recompute_frames();
    else if (frames_set && !bytes_set) {
        const uint32_t ch = uint32_t(std::max(1, s.channels));
        s.bytes = s.codec == Audio::Codec::Sdx2 ? s.frames * ch
                : s.codec == Audio::Codec::Adp4 ? (s.frames * ch + 1) / 2
                : s.frames * ch * uint32_t(std::max(1, s.bits / 8)) / uint32_t(std::max(1, s.ratio));
    }
}

int32_t Portfolio::load_sample(const std::string& path, bool scan_only, uint32_t scan_bytes) {
    std::string host, norm; bool dir = false;
    if (!resolve(path, host, norm, dir) || dir) { rt.log("LoadSample(\"%s\"): not found", path.c_str()); return kErrNotFound; }
    std::ifstream f(host, std::ios::binary);
    std::vector<uint8_t> file((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    Audio::Sample s;
    size_t off = 0, len = 0;
    std::string why;
    if (!parse_aiff(file.data(), file.size(), s, off, len, why)) {
        rt.log("LoadSample(\"%s\"): %s", path.c_str(), why.c_str());
        return kErrNotSupported;
    }
    s.data_offset = uint32_t(off);
    s.data_size = uint32_t(len);
    // ScanSample reads only the header plus the first scan_bytes of sound
    // (streaming players read the rest themselves, at data_offset).
    const size_t keep = scan_only ? std::min<size_t>(len, scan_bytes) : len;
    if (keep) {
        s.addr = alloc(uint32_t(scan_only ? scan_bytes : len), kMemFromTop);
        if (!s.addr) return kErrNoMem;
        s.host_alloc = s.addr;
        rt.mem.write_block(s.addr, file.data() + off, uint32_t(keep));
        if (scan_only) { s.bytes = uint32_t(keep); s.recompute_frames(); }
    } else { s.addr = 0; s.bytes = 0; }
    const int32_t item = audio_new(kAuSample, path);
    rt.audio->add_sample(item, s);
    // The file comes off the disc, so the caller waits for the drive, as for
    // any synchronous read. Return Fire's music thread fades only when time
    // has passed since its last pass, and Choose loads its sounds between
    // starting the music and fading it out; done at once, both fell in the
    // same frame and the fade (which Choose waits for) never began. The
    // caller waits after its result is set (see the LoadSample vectors).
    last_load_bytes_ = uint32_t(off + keep);
    rt.log("LoadSample(\"%s\") -> %d: %d ch, %d bits%s, %.0f Hz, %u frames%s", path.c_str(), item, s.channels, s.bits,
           s.codec == Audio::Codec::Sdx2 ? " SDX2" : s.codec == Audio::Codec::Adp4 ? " ADP4" : "", s.rate, s.frames,
           s.sus_end > s.sus_begin ? ", looped" : "");
    return item;
}

int32_t Portfolio::make_sample(uint32_t numbytes, uint32_t tags) {
    Audio::Sample s;
    s.bits = 16; s.channels = 1; s.rate = 44100;
    s.bytes = numbytes;
    // An AIFF file image already in memory (AF_TAG_IMAGE_ADDRESS/LENGTH): its
    // sound is used where it is with AF_TAG_LEAVE_IN_PLACE, else copied.
    uint32_t image = 0, image_len = 0, in_place = 0;
    tag_value(tags, kAfImageAddress, image); tag_value(tags, kAfImageLength, image_len); tag_value(tags, kAfLeaveInPlace, in_place);
    if (image && image_len && guest_range_ok(image, image_len)) {
        size_t off = 0, len = 0;
        std::string why;
        if (!parse_aiff(&rt.mem.ram[image], image_len, s, off, len, why)) {
            rt.log("CreateSample(image %08X, %u bytes): %s", image, image_len, why.c_str());
            return kErrNotSupported;
        }
        s.data_offset = uint32_t(off);
        s.data_size = uint32_t(len);
        s.bytes = uint32_t(len);
        if (in_place) s.addr = image + uint32_t(off);
        else if (len) {
            s.addr = alloc(uint32_t(len), kMemFromTop);
            if (!s.addr) return kErrNoMem;
            s.host_alloc = s.addr;
            std::vector<uint8_t> tmp(rt.mem.ram.begin() + image + off, rt.mem.ram.begin() + image + off + len);
            rt.mem.write_block(s.addr, tmp.data(), uint32_t(len));
        }
        s.recompute_frames();
    }
    apply_sample_tags(s, tags);
    if (!s.addr && s.bytes) {
        s.addr = alloc(s.bytes, kMemFromTop);
        if (!s.addr) return kErrNoMem;
        s.host_alloc = s.addr;
    }
    if (!s.frames) s.recompute_frames();
    const int32_t item = audio_new(kAuSample, "");
    rt.audio->add_sample(item, s);
    return item;
}

int32_t Portfolio::attach(int32_t ins, int32_t sample, int32_t envelope, const std::string& fifo, uint32_t flags,
                          uint32_t start_at) {
    if (!rt.audio->instrument(ins)) {
        // An attachment to an instrument template applies to every instrument
        // later made from it (Dragon Lore attaches its sound buffer this way).
        if (!templates_.count(ins)) return kErrAudioBadItem;
        const int32_t item = audio_new(kAuAttachment, fifo);
        template_attach_[ins].push_back({item, sample, envelope, fifo, flags, start_at});
        return item;
    }
    Audio::Attachment a;
    a.ins = ins; a.sample = sample; a.envelope = envelope; a.fifo = fifo; a.flags = flags; a.start_at = start_at;
    const int32_t item = audio_new(kAuAttachment, fifo);
    rt.audio->add_attachment(item, a);
    if (rt.cfg.trace) {
        const Audio::Sample* s = rt.audio->sample(sample);
        const Audio::Instrument* in = rt.audio->instrument(ins);
        rt.log("attach %d: instrument %d (%s) <- sample %d: addr %08X, %u bytes, %u frames, %d ch, %d bits, loop %lld-%lld, flags %X",
               item, ins, in ? in->tmpl.c_str() : "?", sample, s ? s->addr : 0, s ? s->bytes : 0, s ? s->frames : 0,
               s ? s->channels : 0, s ? s->bits : 0, (long long)(s ? s->sus_begin : -1), (long long)(s ? s->sus_end : -1), flags);
    }
    return item;
}

int32_t Portfolio::make_envelope(uint32_t points, uint32_t count, int32_t sus_b, int32_t sus_e) {
    Audio::Envelope e;
    for (uint32_t i = 0; i < count && i < 1024; ++i)          // { uint32 time; int32 data; }
        e.points.push_back({int32_t(r32(points + i * 8 + 4)), int32_t(r32(points + i * 8))});
    e.sus_begin = sus_b; e.sus_end = sus_e; e.src = points;
    if (rt.cfg.trace) {
        std::string pt;
        for (const auto& q : e.points) pt += " " + std::to_string(q.second) + "ms:" + std::to_string(q.first);
        rt.log("envelope%s, sustain %d-%d", pt.c_str(), e.sus_begin, e.sus_end);
    }
    const int32_t item = audio_new(kAuEnvelope, "");
    rt.audio->add_envelope(item, e);
    return item;
}

// The audio folio keeps the address of an envelope's points, not a copy, and
// reads them as it plays. Lucienne's Quest makes its music's fade-in from the
// last fade's array and writes the new points just before it starts it; with
// the points copied when it was made, the second tune faded in to 0 and most
// of the game's music was silent. TDORT_OLD_ENV_COPY=1: copied when made.
void Portfolio::read_envelopes(int32_t ins, int32_t att) {
    static const bool old = std::getenv("TDORT_OLD_ENV_COPY") != nullptr;
    if (old) return;
    for (Audio::Envelope* e : rt.audio->envelopes_of(ins, att)) {
        if (!e->src || e->points.empty() || !guest_range_ok(e->src, uint32_t(e->points.size()) * 8)) continue;
        for (size_t i = 0; i < e->points.size(); ++i)
            e->points[i] = {int32_t(r32(e->src + uint32_t(i) * 8 + 4)), int32_t(r32(e->src + uint32_t(i) * 8))};
    }
}

int32_t Portfolio::create_audio_item(uint8_t type, uint32_t tags, const std::string& name) {
    switch (type) {
    case kAuTemplate: {
        std::string n = name;
        uint32_t a = 0;
        if (n.empty() && tag_value(tags, kAfName, a)) n = rstr(a);
        return audio_template(n);
    }
    case kAuInstrument: {
        uint32_t t = 0;
        uint32_t pri = 100;
        tag_value(tags, kAfTemplate, t);
        tag_value(tags, kAfPriority, pri);
        return audio_instrument(int32_t(t), pri);
    }
    case kAuKnob: {
        uint32_t ins = 0;
        tag_value(tags, kAfInstrument, ins);
        const int32_t k = audio_new(kAuKnob, name);
        knobs_[k] = {int32_t(ins), name};
        return k;
    }
    case kAuSample: {
        uint32_t nb = 0;
        tag_value(tags, kAfNumBytes, nb);
        return make_sample(0, tags);
    }
    case kAuCue: {
        const int32_t q = audio_new(kAuCue, name);
        cue_owner_[q] = cur().item;
        // As the folio does (internalCreateAudioCue): a cue gets its signal
        // when it is made, the creating task's lowest free bit. Here it used
        // to get one the first time it fired, from the top bit down, so a
        // task's first cue had 0x40000000 where the console gives 0x100.
        // Cannon Fodder's music thread waits on 0x100 and its front end
        // signals it there. TDORT_OLD_CUE_ALLOC=1: the old way.
        static const bool old_alloc = std::getenv("TDORT_OLD_CUE_ALLOC") != nullptr;
        if (!old_alloc && !tasks_.empty()) {
            HleTask& t = cur();
            uint32_t sig = 0;
            for (uint32_t b = kSigFirstUser; b < 31; ++b) if (!(t.allocated & (1u << b))) { sig = 1u << b; break; }
            if (sig) {
                t.allocated |= sig;
                t.pending &= ~sig;
                w32(t.addr + task::AllocatedSigs, t.allocated);
                w32(t.addr + task::SigBits, t.pending);
                cue_signals_[q] = sig;
                cue_signal_task_[q] = t.item;
            }
        }
        return q;
    }
    case kAuEnvelope: {
        uint32_t pts = 0, cnt = 0, sb = uint32_t(-1), se = uint32_t(-1);
        tag_value(tags, kAfAddress, pts); tag_value(tags, kAfFrames, cnt);
        tag_value(tags, kAfSustainBegin, sb); tag_value(tags, kAfSustainEnd, se);
        return make_envelope(pts, cnt, int32_t(sb), int32_t(se));
    }
    case kAuAttachment: {
        uint32_t ins = 0, smp = 0, env = 0, hook = 0, flags = 0, start = 0;
        tag_value(tags, kAfInstrument, ins); tag_value(tags, kAfSample, smp); tag_value(tags, kAfEnvelope, env);
        if (!ins) tag_value(tags, kAfTemplate, ins);
        tag_value(tags, kAfHookName, hook); tag_value(tags, kAfSetFlags, flags); tag_value(tags, kAfStartAt, start);
        return attach(int32_t(ins), int32_t(smp), int32_t(env), hook ? rstr(hook) : "", flags, start);
    }
    default:
        return audio_new(type, name);   // tunings and anything else: a plain item
    }
}

void Portfolio::audio_deleted(HleItem& it) {
    if (Audio::Sample* s = rt.audio->sample(it.num)) if (s->host_alloc) free_mem(s->host_alloc);
    custom_sample_mem_.erase(it.num);
    rt.audio->remove(it.num);
    knobs_.erase(it.num);
    templates_.erase(it.num);
    template_attach_.erase(it.num);
    ins_template_.erase(it.num);
    abandoned_.erase(it.num);
    for (auto& [t, list] : template_attach_)
        list.erase(std::remove_if(list.begin(), list.end(), [&](const TemplateAttach& a) { return a.item == it.num; }), list.end());
    cue_owner_.erase(it.num);
    // A cue's signal bit goes back to its task when the cue is deleted, as the
    // folio frees it. Kept allocated, the bits ran out after about 23 cues:
    // Twisted makes new cues for each stream, later cues got signal 0, their
    // buffers never reported completion and its sound streamer stopped with
    // "A buffer completion signal was received out of order!".
    // TDORT_OLD_CUE_SIGNALS=1: keep the bits as before.
    static const bool old_cues = std::getenv("TDORT_OLD_CUE_SIGNALS") != nullptr;
    if (auto s = cue_signals_.find(it.num); s != cue_signals_.end() && !old_cues) {
        const uint32_t sig = s->second;
        int32_t owner = 0;
        if (auto o = cue_signal_task_.find(it.num); o != cue_signal_task_.end()) owner = o->second;
        cue_signals_.erase(s);
        cue_signal_task_.erase(it.num);
        bool shared = false;   // another live cue of the same task with this bit
        for (const auto& [c2, s2] : cue_signals_) {
            auto o2 = cue_signal_task_.find(c2);
            if (s2 == sig && o2 != cue_signal_task_.end() && o2->second == owner) { shared = true; break; }
        }
        if (HleTask* t = task_by_item(owner); t && sig && !shared && (sig & ~0xFFu)) {
            t->allocated &= ~sig;
            t->pending &= ~sig;
            w32(t->addr + task::AllocatedSigs, t->allocated);
        }
    }
}

void Portfolio::install_audio(std::map<int32_t, HleFn>& av) {
    Audio& au = *rt.audio;
    au.trace = rt.cfg.trace;
    au.on_cue = [this](int32_t cue) {
        auto o = cue_owner_.find(cue);
        const int32_t task = o != cue_owner_.end() ? o->second : tasks_[0].item;
        uint32_t sig;
        if (auto s = cue_signals_.find(cue); s != cue_signals_.end()) sig = s->second;
        else {
            HleTask* t = task_by_item(task);
            sig = 0;
            if (t) for (uint32_t b = 30; b >= kSigFirstUser; --b) if (!(t->allocated & (1u << b))) { sig = 1u << b; break; }
            if (t) { t->allocated |= sig; w32(t->addr + task::AllocatedSigs, t->allocated); }
            cue_signals_[cue] = sig;
            if (sig) cue_signal_task_[cue] = task;
        }
        if (rt.cfg.trace) rt.log("audio cue %d -> task %d signal %08X", cue, task, sig);
        raise_signal(task, sig);
    };

    // ---- instruments
    av[-10] = [this](Cpu*) {                                 // LoadInstrument(name, device, pri)
        const std::string name = rstr(arg(0));
        const int32_t t = audio_template(name);
        note_patch_file(t, name);
        c.r[0] = uint32_t(audio_instrument(t));
        rt.log("LoadInstrument(\"%s\") -> %d", name.c_str(), int32_t(c.r[0]));
        ins_load_wait();
    };
    av[-1]  = [this](Cpu*) {                                                                // LoadInsTemplate
        const std::string name = rstr(arg(0));
        c.r[0] = uint32_t(audio_template(name));
        note_patch_file(int32_t(c.r[0]), name);
        ins_load_wait();
    };
    av[-2]  = [this](Cpu*) { c.r[0] = uint32_t(audio_instrument(int32_t(arg(0)), arg(1))); };       // AllocInstrument
    av[-24] = [this](Cpu*) {                                                                // UnloadInstrument
        const int32_t ins = int32_t(arg(0));
        const auto t = ins_template_.find(ins);
        const int32_t tmpl = t != ins_template_.end() ? t->second : 0;
        const int32_t r = game_delete_item(ins);
        c.r[0] = uint32_t(r < 0 || !tmpl || old_unload() ? r : unload_template(tmpl));
    };
    av[-23] = [this](Cpu*) { c.r[0] = uint32_t(old_unload() ? game_delete_item(int32_t(arg(0))) : unload_template(int32_t(arg(0)))); };   // UnloadInsTemplate
    av[-25] = [this](Cpu*) {                                                                // FindAudioDevice
        if (!audio_device_) audio_device_ = audio_new(0, "audio");
        c.r[0] = uint32_t(audio_device_);
    };
    av[-26] = [this](Cpu*) {                                                                // DefineInsTemplate(def, len, device, name)
        const uint32_t ia = arg(0), il = arg(1);
        std::vector<uint8_t> img;
        if (ia && il && il < (1u << 20) && guest_range_ok(ia, il)) {
            img.resize(il);
            for (uint32_t i = 0; i < il; ++i) img[i] = r8(ia + i);
        }
        std::string n = arg(3) ? rstr(arg(3)) : "";
        if (n.empty() && !old_template_name()) n = image_name(img.data(), img.size());
        c.r[0] = uint32_t(audio_template(n.empty() ? "custom" : n));
        if (!img.empty()) note_patch(int32_t(c.r[0]), img.data(), img.size());
    };
    av[-45] = [this](Cpu*) {                                                                // CreateInsTemplate(tags)
        const uint32_t tags = arg(0);
        uint32_t a = 0; std::string n;
        if (tag_value(tags, kAfName, a) || tag_value(tags, kTagItemName, a)) n = rstr(a);
        uint32_t ia = 0, il = 0;
        std::vector<uint8_t> img;
        if (tag_value(tags, kAfImageAddress, ia) && tag_value(tags, kAfImageLength, il) && il && il < (1u << 20) && guest_range_ok(ia, il)) {
            img.resize(il);
            for (uint32_t i = 0; i < il; ++i) img[i] = r8(ia + i);
        }
        if (n.empty() && !old_template_name()) n = image_name(img.data(), img.size());
        c.r[0] = uint32_t(audio_template(n.empty() ? "custom" : n));
        if (!img.empty()) note_patch(int32_t(c.r[0]), img.data(), img.size());
    };
    av[-28] = [this](Cpu*) { c.r[0] = 1; };                                                 // GetNumInstruments
    av[-47] = [this](Cpu*) { uint32_t pri = 100; tag_value(arg(1), kAfPriority, pri); c.r[0] = uint32_t(audio_instrument(int32_t(arg(0)), pri)); };       // CreateInstrument(template, tags)
    av[-48] = [this](Cpu*) { c.r[0] = uint32_t(game_delete_item(int32_t(arg(0)))); };            // DeleteInstrument
    // DSP resource queries (deprecated in the SDK): nothing is reported as used.
    av[-13] = [this](Cpu*) { c.r[0] = 0; };                                                 // DSPGetRsrcAlloc
    av[-21] = [this](Cpu*) { c.r[0] = 0; };                                                 // DSPGetInsRsrcUsed
    av[-22] = [this](Cpu*) { c.r[0] = 0; };                                                 // DSPGetTotalRsrcUsed
    av[-27] = [this](Cpu*) { c.r[0] = 0; };                                                 // (reserved)
    // GetAudioFolioInfo(tags): fills each tag's argument with a system-wide
    // setting, as on a multiplayer: AF_TAG_SAMPLE_RATE (46) 44100 as 16.16,
    // AF_TAG_AMPLITUDE (10) the master volume 0x7FFF. Creature Shock scales
    // all its volumes by that master volume; left at 0 the game was silent.
    // TDORT_OLD_FOLIO_INFO=1: fill nothing, as before.
    av[-46] = [this](Cpu*) {
        static const bool old_info = std::getenv("TDORT_OLD_FOLIO_INFO") != nullptr;
        uint32_t t = arg(0);
        for (int n = 0; !old_info && t && n < 64 && guest_range_ok(t, 8); ++n, t += 8) {
            const uint32_t tag = r32(t);
            if (tag == 0) break;                                    // TAG_END
            if (tag == 46) w32(t + 4, 44100u << 16);
            else if (tag == 10) w32(t + 4, 0x7FFF);
        }
        c.r[0] = 0;
    };
    // Probes read a value inside an instrument; the DSP's internals are not
    // modelled, so a probe exists but reads 0 (ReadProbe, SWI 36).
    av[-49] = [this](Cpu*) {                                                                // CreateProbe(ins, output, tags)
        HleItem& p = new_item(ItemKind::Generic, kSubsysAudio, 12, 64, arg(1) ? rstr(arg(1)) : "probe", false);
        c.r[0] = uint32_t(p.num);
    };
    av[-50] = [this](Cpu*) { c.r[0] = uint32_t(delete_item(int32_t(arg(0)))); };            // DeleteProbe

    // ---- knobs
    av[-4] = [this](Cpu*) {                                  // GrabKnob(ins, name)
        if (!rt.audio->instrument(int32_t(arg(0)))) { c.r[0] = uint32_t(kErrAudioBadItem); return; }
        const std::string n = rstr(arg(1));
        const int32_t k = audio_new(kAuKnob, n);
        knobs_[k] = {int32_t(arg(0)), n};
        if (rt.cfg.trace) rt.log("GrabKnob(%d, \"%s\") -> %d", int32_t(arg(0)), n.c_str(), k);
        c.r[0] = uint32_t(k);
    };
    av[-7] = [this](Cpu*) {                                  // GetNumKnobs(ins)
        Audio::Instrument* in = rt.audio->instrument(int32_t(arg(0)));
        c.r[0] = in ? uint32_t(Audio::knob_names(in->tmpl).size()) : 0;
    };
    av[-8] = [this](Cpu*) {                                  // GetKnobName(ins, n)
        Audio::Instrument* in = rt.audio->instrument(int32_t(arg(0)));
        c.r[0] = 0;
        if (!in) return;
        auto names = Audio::knob_names(in->tmpl);
        if (arg(1) >= names.size()) return;
        auto& cache = knob_name_strings_[names[arg(1)]];
        if (!cache) cache = guest_string(names[arg(1)]);
        c.r[0] = cache;
    };

    // ---- samples
    av[-3]  = [this](Cpu*) { last_load_bytes_ = 0; const std::string n = rstr(arg(0)); c.r[0] = uint32_t(load_sample(n, false, 0)); if (last_load_bytes_) { cd_open_cost(); cd_load_wait(last_load_bytes_, n); } };     // LoadSample
    av[-38] = [this](Cpu*) { last_load_bytes_ = 0; const std::string n = rstr(arg(0)); c.r[0] = uint32_t(load_sample(n, false, 0)); if (last_load_bytes_) { cd_open_cost(); cd_load_wait(last_load_bytes_, n); } };     // LoadSampleHere
    av[-12] = [this](Cpu*) { last_load_bytes_ = 0; const std::string n = rstr(arg(0)); c.r[0] = uint32_t(load_sample(n, true, arg(1))); if (last_load_bytes_) { cd_open_cost(); cd_load_wait(last_load_bytes_, n); } }; // ScanSample(name, bufsize)
    // DefineSampleHere(image, numbytes, alloc, free): the folio copies the
    // sound out of the image into memory from the caller's alloc function
    // (size + 4 bytes, MEMTYPE_AUDIO; the size is kept in the first word), and
    // UnloadSample gives it back through the caller's free function. Family
    // Feud's file cache passes its own pair: an image stays locked in the cache
    // until its free function is called, so without the calls the cache never
    // emptied and the game ran out of memory a few questions in. The game's
    // function runs as a call from the folio: it returns to a trap here, which
    // finishes the job (TDORT_OLD_DEFINE_SAMPLE=2: copy from the OS's memory).
    av[-41] = [this](Cpu*) {
        const uint32_t img = arg(0), nb = arg(1), alloc_fn = arg(2), free_fn = arg(3);
        if (!guest_range_ok(img, nb)) { c.r[0] = uint32_t(kErrBadPtr); return; }
        Audio::Sample s; size_t off = 0, len = 0; std::string why;
        if (!parse_aiff(&rt.mem.ram[img], nb, s, off, len, why)) {
            rt.log("DefineSampleHere: %s", why.c_str()); c.r[0] = uint32_t(kErrNotSupported); return;
        }
        static const char* old_env = std::getenv("TDORT_OLD_DEFINE_SAMPLE");
        const bool old_define = old_env && std::string(old_env) == "1";
        const bool os_copy = old_env && std::string(old_env) == "2";
        if (!old_define && !os_copy && len && alloc_fn && free_fn && alloc_fn < kRamEnd && free_fn < kRamEnd) {
            GuestCallback cb;
            cb.kind = 1; cb.ret = c.r[15]; cb.img = img; cb.len = uint32_t(len); cb.off = uint32_t(off); cb.free_fn = free_fn;
            s.data_offset = uint32_t(off); s.data_size = uint32_t(len);
            cb.sample = s;
            guest_callbacks_[cur().item].push_back(cb);
            c.r[0] = uint32_t(len) + 4;
            c.r[1] = 0x00100000u;            // MEMTYPE_AUDIO
            c.r[14] = trap_define_done_;
            c.r[15] = alloc_fn;
            return;
        }
        // No allocator given: the copy comes from the OS's memory. Need for
        // Speed loads each sound family into a scratch buffer, defines its
        // samples, then reuses the buffer; played in place, the engine and
        // crash sounds turned into static and clicks. If that memory runs
        // out, the sound stays where it is (TDORT_OLD_DEFINE_SAMPLE=1: always).
        s.addr = img + uint32_t(off);
        if (!old_define && len) {
            const uint32_t a = alloc(uint32_t(len), kMemFromTop);
            if (a) {
                std::vector<uint8_t> tmp(rt.mem.ram.begin() + img + off, rt.mem.ram.begin() + img + off + len);
                rt.mem.write_block(a, tmp.data(), uint32_t(len));
                s.addr = s.host_alloc = a;
            } else {
                static int said = 0;
                if (said++ < 3) rt.log("DefineSampleHere: no memory for a %zu-byte copy, the sound is played from the image", len);
            }
        }
        s.data_offset = uint32_t(off); s.data_size = uint32_t(len);
        const int32_t item = audio_new(kAuSample, "");
        rt.audio->add_sample(item, s);
        static const bool log_items = std::getenv("TDORT_LOG_AUDIO_ITEMS") != nullptr;
        if (log_items) rt.log("DefineSampleHere(%08X, %u) -> %d", img, nb, item);
        c.r[0] = uint32_t(item);
    };
    // The game's alloc function returned (r0 = its memory, or 0).
    trap_define_done_ = rt.register_trap("DefineSampleHere (after the game's alloc)", [this](Cpu*) {
        auto& stack = guest_callbacks_[cur().item];
        if (stack.empty() || stack.back().kind != 1) { rt.log("DefineSampleHere: alloc returned with nothing waiting"); c.halted = true; return; }
        GuestCallback cb = stack.back();
        stack.pop_back();
        c.r[15] = cb.ret;
        const uint32_t p = c.r[0];
        if (!p || !guest_range_ok(p, cb.len + 4)) {
            rt.log("DefineSampleHere: the game's alloc gave no memory for %u bytes", cb.len + 4);
            c.r[0] = uint32_t(kErrNoMem);
            return;
        }
        w32(p, cb.len);
        std::vector<uint8_t> tmp(rt.mem.ram.begin() + cb.img + cb.off, rt.mem.ram.begin() + cb.img + cb.off + cb.len);
        rt.mem.write_block(p + 4, tmp.data(), cb.len);
        Audio::Sample s = cb.sample;
        s.addr = p + 4;
        s.host_alloc = 0;
        const int32_t item = audio_new(kAuSample, "");
        rt.audio->add_sample(item, s);
        custom_sample_mem_[item] = {cb.free_fn, p, cb.len + 4};
        static const bool log_items = std::getenv("TDORT_LOG_AUDIO_ITEMS") != nullptr;
        if (log_items) rt.log("DefineSampleHere(%08X, %u bytes) -> %d in the game's memory at %08X", cb.img, cb.len, item, p + 4);
        c.r[0] = uint32_t(item);
    });
    // The game's free function returned: UnloadSample's result is 0.
    trap_unload_done_ = rt.register_trap("UnloadSample (after the game's free)", [this](Cpu*) {
        auto& stack = guest_callbacks_[cur().item];
        if (stack.empty() || stack.back().kind != 2) { rt.log("UnloadSample: free returned with nothing waiting"); c.halted = true; return; }
        c.r[15] = stack.back().ret;
        stack.pop_back();
        c.r[0] = 0;
    });
    av[-14] = [this](Cpu*) { c.r[0] = uint32_t(make_sample(arg(0), arg(1))); };             // MakeSample(bytes, tags)
    av[-44] = [this](Cpu*) {                                                                // CreateSample(tags)
        if (std::getenv("TDORT_SLEEP_TRACE"))
            each_tag(arg(0), [&](uint32_t t, uint32_t v) { rt.log("  CreateSample tag %u = %08X", t, v); });
        c.r[0] = uint32_t(make_sample(0, arg(0)));
    };
    av[-39] = [this](Cpu*) {                                 // CreateDelayLine(bytes, channels, loop)
        Audio::Sample s; s.bits = 16; s.channels = int(std::max<uint32_t>(1, arg(1))); s.bytes = arg(0);
        s.addr = s.host_alloc = alloc(std::max<uint32_t>(16, arg(0)), kMemFromTop);
        s.recompute_frames();
        if (arg(2)) { s.sus_begin = 0; s.sus_end = s.frames; }
        const int32_t item = audio_new(kAuSample, "delay line");
        rt.audio->add_sample(item, s);
        c.r[0] = uint32_t(item);
    };
    av[-40] = [this](Cpu*) { c.r[0] = uint32_t(delete_item(int32_t(arg(0)))); };            // DeleteDelayLine
    av[-11] = [this](Cpu*) {                                                                // UnloadSample
        const int32_t item = int32_t(arg(0));
        const auto cm = custom_sample_mem_.find(item);
        const CustomSampleMem mem = cm != custom_sample_mem_.end() ? cm->second : CustomSampleMem{};
        const int32_t r = game_delete_item(item);
        c.r[0] = uint32_t(r);
        if (r == 0 && mem.free_fn) {       // the sound's memory goes back to the game's free function
            GuestCallback cb; cb.kind = 2; cb.ret = c.r[15];
            guest_callbacks_[cur().item].push_back(cb);
            c.r[0] = mem.block; c.r[1] = mem.size;
            c.r[14] = trap_unload_done_;
            c.r[15] = mem.free_fn;
        }
    };
    av[-6]  = [this](Cpu*) { c.r[0] = 0; };                                                 // DebugSample

    // ---- attachments and envelopes
    av[-36] = [this](Cpu*) {                                 // AttachSample(ins, sample, fifo)
        c.r[0] = uint32_t(attach(int32_t(arg(0)), int32_t(arg(1)), 0, arg(2) ? rstr(arg(2)) : "", 0, 0));
    };
    av[-37] = [this](Cpu*) { c.r[0] = uint32_t(game_delete_item(int32_t(arg(0)))); };            // DetachSample
    av[-32] = [this](Cpu*) {                                 // AttachEnvelope(ins, env, name)
        c.r[0] = uint32_t(attach(int32_t(arg(0)), 0, int32_t(arg(1)), arg(2) ? rstr(arg(2)) : "Env", 0, 0));
    };
    av[-33] = [this](Cpu*) { c.r[0] = uint32_t(game_delete_item(int32_t(arg(0)))); };            // DetachEnvelope
    av[-34] = [this](Cpu*) {                                 // CreateEnvelope(points, n, susBegin, susEnd)
        c.r[0] = uint32_t(make_envelope(arg(0), arg(1), int32_t(arg(2)), int32_t(arg(3))));
    };
    av[-35] = [this](Cpu*) { c.r[0] = uint32_t(game_delete_item(int32_t(arg(0)))); };            // DeleteEnvelope

    // ---- tuning and information
    av[-29] = [this](Cpu*) { c.r[0] = 0x10000; };                                           // GetMasterTuning
    av[-30] = [this](Cpu*) { c.r[0] = uint32_t(audio_new(kAuTuning, "")); };                // CreateTuning
    av[-31] = [this](Cpu*) { c.r[0] = uint32_t(delete_item(int32_t(arg(0)))); };            // DeleteTuning
    av[-43] = [this](Cpu*) {                                 // Convert12TET_F16(semitones, cents, frac16 *out)
        const double r = std::pow(2.0, (int32_t(arg(0)) + int32_t(arg(1)) / 100.0) / 12.0);
        if (arg(2)) w32(arg(2), uint32_t(r * 65536.0));
        c.r[0] = 0;
    };
    av[-9] = [this](Cpu*) {                                  // GetAudioItemInfo(item, tags)
        const int32_t id = int32_t(arg(0));
        Audio::Sample* s = rt.audio->sample(id);
        // A compressed sample's width is that of its sound before compression
        // (the ratio is reported beside it), and a scanned file's length the
        // whole file's. Star Control II scans its music, picks a player by the
        // compression, width, channels and rate, and found none for SDX2 one
        // byte wide: no music after its opening film.
        // TDORT_OLD_SAMPLE_INFO=1: width 1, and the length scanned.
        static const bool old_info = std::getenv("TDORT_OLD_SAMPLE_INFO") != nullptr;
        uint32_t whole = s ? s->frames : 0;
        if (s && !old_info && s->bytes && s->data_size > s->bytes) {
            Audio::Sample t = *s;
            t.bytes = s->data_size;
            t.recompute_frames();
            whole = t.frames;
        }
        // A knob's current value. BioFury fades a sound out by reading its
        // Amplitude knob and setting it a step lower until it reaches 0; the
        // value never came, and the game hung there soon after play began.
        // TDORT_OLD_KNOB_VALUE=1: not given.
        static const bool old_knob = std::getenv("TDORT_OLD_KNOB_VALUE") != nullptr;
        const auto knob = knobs_.find(id);
        uint32_t p = arg(1);
        for (int guard = 0; p && guard < 256; ++guard, p += 8) {
            const uint32_t t = r32(p);
            if (t == kTagEnd) break;
            if (t == kTagJump) { p = r32(p + 4) - 8; continue; }
            uint32_t v = r32(p + 4);
            if (t == kAfStatus) v = uint32_t(rt.audio->status(id));
            else if (t == kAfCurrent && !old_knob) {
                if (knob != knobs_.end()) v = uint32_t(rt.audio->knob_now(knob->second.first, knob->second.second));
            }
            else if (s) switch (t) {
                case kAfAddress: v = s->addr; break;
                case kAfNumBytes: v = s->bytes; break;
                case kAfFrames: v = whole; break;
                case kAfChannels: v = uint32_t(s->channels); break;
                case kAfWidth: v = s->codec == Audio::Codec::Pcm || !old_info ? uint32_t(std::max(1, s->bits / 8)) : 1; break;
                case kAfNumBits: v = uint32_t(s->bits); break;
                case kAfSampleRate: v = uint32_t(s->rate * 65536.0); break;
                case kAfBaseNote: v = uint32_t(s->base_note); break;
                case kAfDetune: v = uint32_t(s->detune); break;
                case kAfSustainBegin: v = uint32_t(s->sus_begin); break;
                case kAfSustainEnd: v = uint32_t(s->sus_end); break;
                case kAfReleaseBegin: v = uint32_t(s->rel_begin); break;
                case kAfReleaseEnd: v = uint32_t(s->rel_end); break;
                case kAfDataOffset: v = s->data_offset; break;
                case kAfDataSize: v = s->data_size; break;
                case kAfBaseFreq: v = uint32_t(440.0 * std::pow(2.0, (s->base_note - 69) / 12.0) * 65536.0); break;
                case kAfCompressionType:
                    v = s->codec == Audio::Codec::Sdx2 ? kFourccSdx2 : s->codec == Audio::Codec::Adp4 ? kFourccAdp4 : 0; break;
                case kAfCompressionRatio:
                    v = s->codec == Audio::Codec::Sdx2 ? 2 : s->codec == Audio::Codec::Adp4 ? 4 : 1; break;
                default: break;
            }
            w32(p + 4, v);
        }
        c.r[0] = 0;
    };
}

void Portfolio::install_audio_swis() {
    auto A = [this](uint32_t n, const char* name, HleFn fn) { rt.register_swi(kAudioSwi + n, std::string("audio:") + name, std::move(fn)); };
    A(31, "IncrementGlobalIndex", [this](Cpu*) { c.r[0] = 0; });
    A(34, "EnableAudioInput", [this](Cpu*) { c.r[0] = 0; });                 // no audio input: accepted, stays silent
    A(35, "SetAudioFolioInfo", [this](Cpu*) { c.r[0] = 0; });
    A(36, "ReadProbe", [this](Cpu*) { if (guest_range_ok(arg(1), 4)) w32(arg(1), 0); c.r[0] = 0; });
    auto knob_tweak = [this](Cpu*) {
        auto k = knobs_.find(int32_t(arg(0)));
        if (k == knobs_.end()) { c.r[0] = uint32_t(kErrAudioBadItem); return; }
        rt.audio->set_knob(k->second.first, k->second.second, int32_t(arg(1)));
        rt.audio->last_tweak = int32_t(arg(1));
        c.r[0] = 0;
    };
    A(0, "TweakKnob", knob_tweak);
    A(17, "TweakRawKnob", knob_tweak);
    A(1, "StartInstrument", [this](Cpu*) {
        int32_t amp = -1, rate = -1, pitch = -1, vel = -1; uint32_t freq = 0;
        each_tag(arg(1), [&](uint32_t t, uint32_t a) {
            if (rt.cfg.trace) rt.log("  StartInstrument(%d) tag %u = %08X", int32_t(arg(0)), t, a);
            if (t == kAfAmplitude) amp = int32_t(a);
            else if (t == kAfRate) rate = int32_t(a);
            else if (t == kAfPitch) pitch = int32_t(a);
            else if (t == kAfVelocity) vel = int32_t(a);
            else if (t == kAfFrequency) freq = a;
        });
        if (!rt.audio->instrument(int32_t(arg(0)))) { c.r[0] = uint32_t(kErrAudioBadItem); return; }
        read_envelopes(int32_t(arg(0)), 0);
        if (Audio::Instrument* in = rt.audio->instrument(int32_t(arg(0)))) in->started = c.cycles;
        rt.audio->start(int32_t(arg(0)), amp, rate, pitch, vel, freq);
        // Making an instrument takes the console about 4 ms. MegaRace plays its
        // speech on two voices, the second made and started after the first is
        // running: 3.8 to 4.8 ms apart on the console, a slight echo. Started at
        // the same moment they added up in full, 3.5 dB louder. Only a second
        // voice of the same sample is held back; between two sounds nobody hears it.
        // TDORT_OLD_VOICE_START=1: at the same moment.
        static const bool old_start = std::getenv("TDORT_OLD_VOICE_START") != nullptr;
        if (voice_frame_ != frame_no_) { voice_frame_ = frame_no_; voices_made_ = 0; voice_samples_.clear(); }
        if (Audio::Instrument* in = rt.audio->instrument(int32_t(arg(0)))) {
            in->start_wait = 0;
            for (int32_t aid : in->atts) {
                const Audio::Attachment* a = rt.audio->attachment(aid);
                if (!a || a->envelope) continue;
                const auto [first, fresh] = voice_samples_.emplace(a->sample, voices_made_);
                if (!fresh && !old_start) in->start_wait = std::min((voices_made_ - first->second) * 185, 700);
                break;
            }
        }
        c.r[0] = 0;
    });
    // The folio checks the item first: a call with something that is not an
    // instrument (or attachment) returns AF_ERR_BADITEM instead of doing
    // nothing and succeeding. TDORT_OLD_AUDIO_RULES=1: succeed as before.
    auto bad = [this](int32_t n, uint8_t type, const char* call) {
        if (old_audio_rules() || audio_item(n, type)) return false;
        refused(call, type == kAuInstrument ? "not an instrument" : "not an attachment");
        c.r[0] = uint32_t(kErrAudioBadItem);
        return true;
    };
    A(2, "ReleaseInstrument", [this, bad](Cpu*) { if (bad(int32_t(arg(0)), kAuInstrument, "ReleaseInstrument")) return; read_envelopes(int32_t(arg(0)), 0); rt.audio->release(int32_t(arg(0))); c.r[0] = 0; });
    A(3, "StopInstrument", [this, bad](Cpu*) { if (bad(int32_t(arg(0)), kAuInstrument, "StopInstrument")) return; rt.audio->stop(int32_t(arg(0))); c.r[0] = 0; });
    A(4, "TuneInsTemplate", [this](Cpu*) { c.r[0] = 0; });
    A(5, "TuneInstrument", [this](Cpu*) { c.r[0] = 0; });
    A(8, "ConnectInstruments", [this](Cpu*) {
        // A name the program doesn't have is refused. Jurassic Park Interactive
        // connects its films' left and right output, then tries "Output", which
        // that stereo player doesn't have: accepted, the sound was added once
        // more, 3.7 dB too loud. TDORT_OLD_CONNECT_NAME=1: any name.
        static const bool old_name = std::getenv("TDORT_OLD_CONNECT_NAME") != nullptr;
        std::string from = rstr(arg(1)), to = rstr(arg(3));
        if (!old_name && (!dsp_port(int32_t(arg(0)), from) || !dsp_port(int32_t(arg(2)), to))) {
            if (rt.cfg.trace) rt.log("Connect %d.\"%s\" -> %d.\"%s\": no such name", int32_t(arg(0)), from.c_str(), int32_t(arg(2)), to.c_str());
            c.r[0] = uint32_t(kErrAudioBadName);
            return;
        }
        rt.audio->connect(int32_t(arg(0)), from, int32_t(arg(2)), to);
        if (rt.cfg.trace) rt.log("Connect %d.\"%s\" -> %d.\"%s\"", int32_t(arg(0)), rstr(arg(1)).c_str(), int32_t(arg(2)), rstr(arg(3)).c_str());
        c.r[0] = 0;
    });
    A(12, "DisconnectInstruments", [this](Cpu*) {
        std::string from = rstr(arg(1)), to = rstr(arg(3));
        dsp_port(int32_t(arg(0)), from); dsp_port(int32_t(arg(2)), to);      // spelled as when it was connected
        rt.audio->disconnect(int32_t(arg(0)), from, int32_t(arg(2)), to);
        c.r[0] = 0;
    });
    A(9, "TraceAudio", [this](Cpu*) { c.r[0] = 0; });
    // Audio SWI 7 with tag 102 reads a DSP register back. Slam 'n Jam downloads
    // a table into its DSP program through two knobs, handshaking by polling
    // this until the register echoes the knob value it just wrote. Nothing runs
    // on a DSP here, so the echo is that last written value.
    A(7, "ReadDSPRegister", [this](Cpu*) {
        uint32_t reg = 0;
        c.r[0] = tag_value(arg(0), 102, reg) ? uint32_t(rt.audio->last_tweak) : 0;
    });
    A(10, "AllocAmplitude", [this](Cpu*) { c.r[0] = arg(0); });
    A(11, "FreeAmplitude", [this](Cpu*) { c.r[0] = 0; });
    A(15, "SetAudioRate", [this](Cpu*) { set_audio_rate(arg(1)); c.r[0] = 0; });            // (owner, frac16 Hz)
    A(16, "SetAudioDuration", [this](Cpu*) {                                               // (owner, sample frames per tick)
        if (arg(1)) set_audio_rate(uint32_t((44100ull << 16) / arg(1)));
        c.r[0] = 0;
    });
    A(18, "StartAttachment", [this, bad](Cpu*) { if (bad(int32_t(arg(0)), kAuAttachment, "StartAttachment")) return; read_envelopes(0, int32_t(arg(0))); rt.audio->start_attachment(int32_t(arg(0))); c.r[0] = 0; });
    A(19, "ReleaseAttachment", [this, bad](Cpu*) { if (bad(int32_t(arg(0)), kAuAttachment, "ReleaseAttachment")) return; rt.audio->release_attachment(int32_t(arg(0))); c.r[0] = 0; });
    A(20, "StopAttachment", [this, bad](Cpu*) { if (bad(int32_t(arg(0)), kAuAttachment, "StopAttachment")) return; rt.audio->stop_attachment(int32_t(arg(0))); c.r[0] = 0; });
    A(21, "LinkAttachments", [this](Cpu*) {
        Audio::Attachment* a = rt.audio->attachment(int32_t(arg(0)));
        if (!a) { c.r[0] = uint32_t(kErrAudioBadItem); return; }
        a->next = int32_t(arg(1));
        c.r[0] = 0;
    });
    A(22, "MonitorAttachment", [this](Cpu*) {               // (attachment, cue, index)
        Audio::Attachment* a = rt.audio->attachment(int32_t(arg(0)));
        if (!a) { c.r[0] = uint32_t(kErrAudioBadItem); return; }
        a->cue = int32_t(arg(1)); a->cue_at = int32_t(arg(2));
        c.r[0] = 0;
    });
    A(23, "SetMasterTuning", [this](Cpu*) { c.r[0] = 0; });
    // AbandonInstrument stops an instrument and leaves it for AdoptInstrument,
    // which hands back an abandoned instrument of that template, or 0 when
    // there is none (the music library then makes a new one).
    A(24, "AbandonInstrument", [this](Cpu*) {
        const int32_t ins = int32_t(arg(0));
        if (!rt.audio->instrument(ins)) { c.r[0] = uint32_t(kErrAudioBadItem); return; }
        rt.audio->stop(ins);
        abandoned_.insert(ins);
        c.r[0] = 0;
    });
    A(25, "AdoptInstrument", [this](Cpu*) {
        const int32_t tmpl = int32_t(arg(0));
        if (!templates_.count(tmpl)) { c.r[0] = uint32_t(kErrAudioBadItem); return; }
        if (std::getenv("TDORT_OLD_ADOPT")) { c.r[0] = uint32_t(audio_instrument(tmpl)); return; }
        for (auto it = abandoned_.begin(); it != abandoned_.end(); ++it) {
            auto t = ins_template_.find(*it);
            if (t != ins_template_.end() && t->second == tmpl) { c.r[0] = uint32_t(*it); abandoned_.erase(it); return; }
        }
        c.r[0] = 0;
    });
    A(26, "ScavengeInstrument", [this](Cpu*) {
        static const bool old = std::getenv("TDORT_OLD_SCAVENGE") != nullptr;
        const int32_t t = int32_t(arg(0));
        c.r[0] = uint32_t(old ? audio_instrument(t) : scavenge_instrument(t, arg(1) & 0xFF, arg(2)));
    });
    A(27, "SetAudioItemInfo", [this](Cpu*) {
        if (std::getenv("TDORT_SLEEP_TRACE"))
            each_tag(arg(1), [&](uint32_t t, uint32_t v) { rt.log("  SetAudioItemInfo(%d) tag %u = %08X", int32_t(arg(0)), t, v); });
        if (Audio::Sample* s = rt.audio->sample(int32_t(arg(0)))) apply_sample_tags(*s, arg(1));
        else if (Audio::Attachment* a = rt.audio->attachment(int32_t(arg(0)))) {
            each_tag(arg(1), [&](uint32_t t, uint32_t v) {
                if (t == kAfSetFlags) a->flags |= v;
                else if (t == kAfClearFlags) a->flags &= ~v;
                else if (t == kAfStartAt) a->start_at = v;
                else if (t == kAfSample) a->sample = int32_t(v);
            });
        }
        c.r[0] = 0;
    });
    A(28, "PauseInstrument", [this, bad](Cpu*) {
        if (bad(int32_t(arg(0)), kAuInstrument, "PauseInstrument")) return;
        if (Audio::Instrument* in = rt.audio->instrument(int32_t(arg(0)))) in->paused = true;
        c.r[0] = 0;
    });
    A(29, "ResumeInstrument", [this, bad](Cpu*) {
        if (bad(int32_t(arg(0)), kAuInstrument, "ResumeInstrument")) return;
        if (Audio::Instrument* in = rt.audio->instrument(int32_t(arg(0)))) in->paused = false;
        c.r[0] = 0;
    });
    A(30, "WhereAttachment", [this](Cpu*) {
        Audio::Attachment* a = rt.audio->attachment(int32_t(arg(0)));
        if (!a) { c.r[0] = uint32_t(kErrAudioBadItem); return; }
        // Portfolio returns a byte offset into the sample (an envelope gives
        // its segment index). Wing Commander III waits for it to reach the
        // sample's byte length. TDORT_OLD_WHERE_FRAMES returns frames.
        static const bool old = std::getenv("TDORT_OLD_WHERE_FRAMES") != nullptr;
        if (!old && a->sample)
            c.r[0] = uint32_t(int64_t(double(int64_t(a->pos)) * rt.audio->attachment_bytes_per_frame(int32_t(arg(0)))));
        else
            c.r[0] = uint32_t(a->pos);
        // The console reads the sound channel's address and takes the sample's
        // from it. Once a sample has played to its end the channel is on the
        // folio's block of silence, or on the next sample linked to it, so the
        // offset is far past the end. Insector War waits for one sound by the
        // length of another, longer one, and hung on its character selection.
        // Measured with the disc in Opera: silence at 001FB540, 32 bytes, over
        // and over. TDORT_OLD_WHERE_ENDED=1: stays at the end.
        static const bool old_ended = std::getenv("TDORT_OLD_WHERE_ENDED") != nullptr;
        const Audio::Sample* smp = a->sample ? rt.audio->sample(a->sample) : nullptr;
        if (!old && !old_ended && smp && smp->addr && smp->frames && !a->active && !a->envelope && a->pos >= double(smp->frames)) {
            uint32_t at = 0x001FB540 + uint32_t(rt.audio->frames_out() * 2 & 0x1E);
            if (const Audio::Instrument* in = rt.audio->instrument(a->ins))
                for (int32_t o : in->atts) {
                    const Audio::Attachment* b = rt.audio->attachment(o);
                    if (!b || !b->active || b->envelope || b->fifo != a->fifo) continue;
                    const Audio::Sample* t = rt.audio->sample(b->sample);
                    if (t && t->addr) at = t->addr + uint32_t(double(int64_t(b->pos)) * rt.audio->attachment_bytes_per_frame(o));
                }
            c.r[0] = at - smp->addr;
        }
        if (rt.cfg.trace) rt.log("WhereAttachment(%d) -> %u (frame %lld of %s)", int32_t(arg(0)), c.r[0], (long long)a->pos, a->sample ? "a sample" : "an envelope");
    });
    A(32, "BendInstrumentPitch", [this, bad](Cpu*) {
        if (bad(int32_t(arg(0)), kAuInstrument, "BendInstrumentPitch")) return;
        if (Audio::Instrument* in = rt.audio->instrument(int32_t(arg(0)))) in->bend = arg(1) / 65536.0;
        c.r[0] = 0;
    });
    A(38, "GetAudioFrameCount", [this](Cpu*) { c.r[0] = uint32_t(rt.audio->frames_out()); });
    A(39, "GetAudioCyclesUsed", [this](Cpu*) { c.r[0] = 0; });
}

} // namespace tdort
