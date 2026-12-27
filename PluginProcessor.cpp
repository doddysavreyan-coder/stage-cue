#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <algorithm>
#include <cmath>

StageCueProcessor::StageCueProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true))
{
    for (auto* songName : { "SONG 1", "SONG 2" })
    {
        Song s;
        s.name = songName;
        s.id = nextSongId++;
        for (auto* secName : { "START", "INTRO", "ALL IN", "!STOP" })
        {
            Section c;
            c.name = secName;
            s.sections.push_back (c);
        }
        songs.push_back (s);
    }

    // Beri setiap section note yang unik, berurutan mulai dari C1 (36).
    {
        int n = baseNote;
        for (auto& s : songs)
            for (auto& c : s.sections)
                c.note = n++;
    }

    oscRx.addListener (this);
    noteTimer.fn = [this] { noteTick(); };
    tickTimer.fn = [this] { tick(); };
    tickTimer.startTimer (20);

    // Mac/Linux: port virtual "StageCue". Windows: cari port loopMIDI.
    if (! selectMidiOutput ({}))
        for (auto& d : juce::MidiOutput::getAvailableDevices())
            if (d.name.containsIgnoreCase ("loopMIDI"))
            {
                selectMidiOutput (d.identifier);
                break;
            }

    loopNote = songs[0].sections[0].note;
}

StageCueProcessor::~StageCueProcessor()
{
    tickTimer.stopTimer();
    noteTimer.stopTimer();
    oscRx.removeListener (this);
    oscRx.disconnect();
}

// ------------------------------------------------------------------ audio / playhead

void StageCueProcessor::processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer& midi)
{
    // Audio lewat apa adanya; kita hanya membaca posisi transport host.
    if (auto* ph = getPlayHead())
        if (auto pos = ph->getPosition())
        {
            hostPlaying = pos->getIsPlaying();
            if (auto p = pos->getPpqPosition())
                hostPpq = *p;
            if (auto b = pos->getBpm())
                hostBpm = *b;
            if (auto ts = pos->getTimeSignature())
            {
                tsNum = ts->numerator;
                tsDen = ts->denominator;
            }
        }

    // Note dari piano roll hanya dibaca saat memutar. Channel 16 diabaikan (itu keluaran kita sendiri).
    if (hostPlaying.load() && getSampleRate() > 0.0)
        for (const auto meta : midi)
        {
            const auto msg = meta.getMessage();
            if (! msg.isNoteOn() || msg.getChannel() == midiChannel)
                continue;

            const double ppq = hostPpq.load() + meta.samplePosition / getSampleRate() * hostBpm.load() / 60.0;
            const auto w = cueFifo.write (1);
            if (w.blockSize1 > 0)
                cueBuf[w.startIndex1] = { msg.getNoteNumber(), ppq };
        }

    midi.clear();
}

// Note milik section = posisi awal section itu. Note 26 = loop section yang sedang lewat.
void StageCueProcessor::readCues()
{
    bool moved = false;

    while (cueFifo.getNumReady() > 0)
    {
        CueEvent e;
        {
            const auto r = cueFifo.read (1);
            e = cueBuf[r.startIndex1];
        }

        if (e.note == loopCueNote)
        {
            double best = -1.0;
            for (auto& s : songs)
                for (auto& c : s.sections)
                    if (c.startPpq >= 0.0 && c.startPpq <= e.ppq + 1e-3 && c.startPpq >= best)
                    {
                        best = c.startPpq;
                        loopNote = c.note;
                    }

            if (best >= 0.0)
            {
                loopOn = true;
                loopFired = false;
                moved = true;
            }
            continue;
        }

        for (int i = 0; i < (int) songs.size(); ++i)
            for (auto& c : songs[(size_t) i].sections)
                if (c.note == e.note)
                {
                    if (std::abs (c.startPpq - e.ppq) > 1e-3)
                    {
                        c.startPpq = e.ppq;
                        moved = true;
                    }
                }
    }

    if (moved)
        changed();
}

int StageCueProcessor::barOf (double ppq) const
{
    const double beatsPerBar = juce::jmax (1, tsNum.load()) * 4.0 / juce::jmax (1, tsDen.load());
    return (int) std::floor (ppq / beatsPerBar) + 1;
}

// ------------------------------------------------------------------ edit daftar

int StageCueProcessor::freeNote() const
{
    for (int n = baseNote; n <= 127; ++n)
    {
        bool used = false;
        for (auto& s : songs)
            for (auto& c : s.sections)
                if (c.note == n)
                    used = true;
        if (! used)
            return n;
    }
    return 127;
}

void StageCueProcessor::clampSel()
{
    if (songs.empty())
    {
        selSong = selSec = 0;
        return;
    }
    selSong = juce::jlimit (0, (int) songs.size() - 1, selSong);
    selSec = juce::jlimit (0, juce::jmax (0, (int) songs[(size_t) selSong].sections.size() - 1), selSec);
}

// Mode Chronological: lagu dan section diurutkan menurut posisi hasil CAPTURE
// (yang belum di-capture ditaruh di akhir, urutannya dipertahankan).
void StageCueProcessor::applyOrder()
{
    if (! chronological || songs.empty())
        return;

    clampSel();
    const int selId = songs[(size_t) selSong].id;
    const auto& curSecs = songs[(size_t) selSong].sections;
    const int selNote = selSec < (int) curSecs.size() ? curSecs[(size_t) selSec].note : -1;

    auto key = [] (double v) { return v >= 0.0 ? v : 1.0e18; };

    for (auto& s : songs)
        std::stable_sort (s.sections.begin(), s.sections.end(),
                          [&] (const Section& a, const Section& b) { return key (a.startPpq) < key (b.startPpq); });

    auto firstOf = [&] (const Song& s)
    {
        double m = 1.0e18;
        for (auto& c : s.sections)
            if (c.startPpq >= 0.0)
                m = juce::jmin (m, c.startPpq);
        return m;
    };

    std::stable_sort (songs.begin(), songs.end(),
                      [&] (const Song& a, const Song& b) { return firstOf (a) < firstOf (b); });

    for (int i = 0; i < (int) songs.size(); ++i)
        if (songs[(size_t) i].id == selId)
        {
            selSong = i;
            break;
        }

    for (int j = 0; j < (int) songs[(size_t) selSong].sections.size(); ++j)
        if (songs[(size_t) selSong].sections[(size_t) j].note == selNote)
        {
            selSec = j;
            break;
        }
}

void StageCueProcessor::changed()
{
    applyOrder();
    clampSel();
    if (onChanged)
        onChanged();
    sendOscState();
}

void StageCueProcessor::addSong (const juce::String& name)
{
    Song s;
    s.name = name;
    s.id = nextSongId++;
    songs.push_back (s);
    selSong = (int) songs.size() - 1;
    selSec = 0;
    changed();
}

void StageCueProcessor::addSection (int song, const juce::String& name)
{
    if (song < 0 || song >= (int) songs.size())
        return;

    Section c;
    c.name = name;
    c.note = freeNote();
    songs[(size_t) song].sections.push_back (c);
    selSong = song;
    selSec = (int) songs[(size_t) song].sections.size() - 1;
    changed();
}

void StageCueProcessor::renameSong (int song, const juce::String& name)
{
    if (song >= 0 && song < (int) songs.size())
    {
        songs[(size_t) song].name = name;
        changed();
    }
}

void StageCueProcessor::renameSection (int song, int sec, const juce::String& name)
{
    if (song >= 0 && song < (int) songs.size()
        && sec >= 0 && sec < (int) songs[(size_t) song].sections.size())
    {
        songs[(size_t) song].sections[(size_t) sec].name = name;
        changed();
    }
}

void StageCueProcessor::removeSong (int song)
{
    if (song >= 0 && song < (int) songs.size())
    {
        songs.erase (songs.begin() + song);
        selSec = 0;
        changed();
    }
}

void StageCueProcessor::removeSection (int song, int sec)
{
    if (song >= 0 && song < (int) songs.size()
        && sec >= 0 && sec < (int) songs[(size_t) song].sections.size())
    {
        auto& v = songs[(size_t) song].sections;
        v.erase (v.begin() + sec);
        changed();
    }
}

void StageCueProcessor::moveSong (int dir)
{
    if (chronological)
        return;
    const int to = selSong + dir;
    if (to < 0 || to >= (int) songs.size())
        return;
    std::swap (songs[(size_t) selSong], songs[(size_t) to]);
    selSong = to;
    changed();
}

void StageCueProcessor::moveSection (int dir)
{
    if (chronological || songs.empty())
        return;
    auto& v = songs[(size_t) selSong].sections;
    const int to = selSec + dir;
    if (to < 0 || to >= (int) v.size())
        return;
    std::swap (v[(size_t) selSec], v[(size_t) to]);
    selSec = to;
    changed();
}

void StageCueProcessor::captureSection()
{
    if (songs.empty() || songs[(size_t) selSong].sections.empty())
        return;
    songs[(size_t) selSong].sections[(size_t) selSec].startPpq = hostPpq.load();
    changed();
}

void StageCueProcessor::setChronological (bool on)
{
    chronological = on;
    changed();
}

// ------------------------------------------------------------------ navigasi & transport

void StageCueProcessor::cue (int song, int sec)
{
    if (songs.empty())
        return;
    selSong = song;
    selSec = sec;
    clampSel();
    if (! songs[(size_t) selSong].sections.empty())
        loopNote = songs[(size_t) selSong].sections[(size_t) selSec].note;
    changed();
}

void StageCueProcessor::locate (int song, int sec)
{
    cue (song, sec);
    if (songs.empty() || songs[(size_t) selSong].sections.empty())
        return;
    sendNote (songs[(size_t) selSong].sections[(size_t) selSec].note);
}

void StageCueProcessor::playSelected()
{
    locate (selSong, selSec);
    sendNote (playNote);
}

void StageCueProcessor::playSongFirst()
{
    locate (selSong, 0);
    sendNote (playNote);
}

void StageCueProcessor::resume()        { sendNote (playNote); }
void StageCueProcessor::stopPlayback()  { sendNote (stopNote); }

void StageCueProcessor::songCue (int dir)
{
    const int to = selSong + dir;
    if (to >= 0 && to < (int) songs.size())
        cue (to, 0);
}

void StageCueProcessor::songJump (int dir)
{
    const int to = selSong + dir;
    if (to >= 0 && to < (int) songs.size())
    {
        locate (to, 0);
        sendNote (playNote);
    }
}

void StageCueProcessor::sectionCue (int dir)
{
    if (songs.empty())
        return;
    const int to = selSec + dir;
    if (to >= 0 && to < (int) songs[(size_t) selSong].sections.size())
        cue (selSong, to);
}

void StageCueProcessor::sectionJump (int dir)
{
    if (songs.empty())
        return;
    const int to = selSec + dir;
    if (to >= 0 && to < (int) songs[(size_t) selSong].sections.size())
    {
        locate (selSong, to);
        sendNote (playNote);
    }
}

void StageCueProcessor::setLoop (bool on)
{
    loopOn = on;
    loopFired = false;
    if (! on)
        return;

    const int ps = playSong.load(), pc = playSec.load();
    if (ps >= 0 && ps < (int) songs.size() && pc >= 0 && pc < (int) songs[(size_t) ps].sections.size())
        loopNote = songs[(size_t) ps].sections[(size_t) pc].note;
    else if (! songs.empty() && ! songs[(size_t) selSong].sections.empty())
        loopNote = songs[(size_t) selSong].sections[(size_t) selSec].note;
}

// ------------------------------------------------------------------ logika otomatis

void StageCueProcessor::handleStop (int song)
{
    if (autoStop)
        sendNote (stopNote);

    // Auto Next: cue (dan locate) ke lagu berikutnya. Kalau Auto Stop mati, playback lanjut.
    if (autoNext && song + 1 < (int) songs.size())
        locate (song + 1, 0);
}

void StageCueProcessor::tick()
{
    readCues();

    const bool playing = hostPlaying.load();
    const double ppq = hostPpq.load();

    struct Pt { double start; int song, sec; };
    std::vector<Pt> tl;
    for (int i = 0; i < (int) songs.size(); ++i)
        for (int j = 0; j < (int) songs[(size_t) i].sections.size(); ++j)
            if (songs[(size_t) i].sections[(size_t) j].startPpq >= 0.0)
                tl.push_back ({ songs[(size_t) i].sections[(size_t) j].startPpq, i, j });

    std::sort (tl.begin(), tl.end(), [] (const Pt& a, const Pt& b) { return a.start < b.start; });

    int cur = -1;
    for (int k = 0; k < (int) tl.size(); ++k)
        if (tl[(size_t) k].start <= ppq + 1e-4)
            cur = k;

    posSong = cur >= 0 ? tl[(size_t) cur].song : -1;
    posSec  = cur >= 0 ? tl[(size_t) cur].sec  : -1;

    const int newSong = (playing && cur >= 0) ? tl[(size_t) cur].song : -1;
    const int newSec  = (playing && cur >= 0) ? tl[(size_t) cur].sec  : -1;

    if (newSong != playSong.load() || newSec != playSec.load())
    {
        playSong = newSong;
        playSec = newSec;

        if (onChanged)
            onChanged();
        sendOscState();
    }

    // !STOP hanya berlaku kalau playhead benar-benar MELEWATI titiknya saat memutar.
    // Menekan Play setelahnya, melompat, atau CAPTURE saat playing tidak dihitung.
    const bool moving = playing && prevPlaying && ppq > prevPpq && ppq - prevPpq < 2.0;
    const double from = prevPpq;
    prevPpq = ppq;
    prevPlaying = playing;

    if (moving)
    {
        // Titik akhir section yang sedang di-loop: di situ Auto Loop yang menang, bukan !STOP.
        double loopEnd = -1.0;
        if (loopOn)
            for (auto& s : songs)
                for (auto& c : s.sections)
                    if (c.note == loopNote && c.startPpq >= 0.0)
                        for (auto& p : tl)
                            if (p.start > c.startPpq + 1e-4)
                            {
                                loopEnd = p.start;
                                break;
                            }

        for (auto& p : tl)
            if (isStopName (songs[(size_t) p.song].sections[(size_t) p.sec].name)
                && from - 0.1 < p.start && p.start <= ppq + 1e-4
                && std::abs (p.start - lastStopPpq) > 1e-3
                && std::abs (p.start - loopEnd) > 1e-4)
            {
                lastStopPpq = p.start;
                handleStop (p.song);
                break;
            }
    }

    if (ppq < lastStopPpq - 0.5 || ppq > lastStopPpq + 2.0)
        lastStopPpq = -1.0;

    // Auto Loop: ulangi section yang di-cue sampai section berikutnya (menurut posisi) dimulai.
    if (loopOn && playing && loopNote >= 0)
    {
        const Section* target = nullptr;
        for (auto& s : songs)
            for (auto& c : s.sections)
                if (c.note == loopNote)
                    target = &c;

        if (target != nullptr && target->startPpq >= 0.0)
        {
            double end = -1.0;
            for (auto& p : tl)
                if (p.start > target->startPpq + 1e-4)
                {
                    end = p.start;
                    break;
                }

            if (end > 0.0)
            {
                // Kirim sekitar 60 ms lebih awal untuk menutup jeda MIDI.
                const double lead = hostBpm.load() / 60.0 * 0.06;

                if (ppq >= end - lead && ppq < end + 1.0 && ! loopFired)
                {
                    loopFired = true;
                    sendNote (target->note);
                }
                else if (ppq < end - 0.5)
                {
                    loopFired = false;
                }
            }
        }
    }
}

// ------------------------------------------------------------------ MIDI out

bool StageCueProcessor::selectMidiOutput (const juce::String& identifier)
{
    midiOut.reset();

    if (identifier.isEmpty())
        midiOut = juce::MidiOutput::createNewDevice ("StageCue");   // tidak didukung di Windows
    else
        midiOut = juce::MidiOutput::openDevice (identifier);

    return midiOut != nullptr;
}

// Note dikirim satu per satu (on, lalu off di tick berikutnya) supaya tiap perintah terbaca terpisah.
void StageCueProcessor::sendNote (int note)
{
    queue.add (juce::jlimit (0, 127, note));
    if (! noteTimer.isTimerRunning())
    {
        noteTimer.startTimer (30);
        noteTick();                 // note pertama langsung dikirim, tanpa menunggu 30 ms
    }
}

void StageCueProcessor::noteTick()
{
    if (midiOut == nullptr)
    {
        queue.clear();
        noteIsOn = -1;
        noteTimer.stopTimer();
        return;
    }

    if (noteIsOn >= 0)
    {
        midiOut->sendMessageNow (juce::MidiMessage::noteOff (midiChannel, noteIsOn));
        noteIsOn = -1;
        if (queue.isEmpty())
            noteTimer.stopTimer();
        return;
    }

    if (! queue.isEmpty())
    {
        noteIsOn = queue[0];
        queue.remove (0);
        midiOut->sendMessageNow (juce::MidiMessage::noteOn (midiChannel, noteIsOn, (juce::uint8) 100));
    }
    else
    {
        noteTimer.stopTimer();
    }
}

// ------------------------------------------------------------------ OSC

void StageCueProcessor::applyOsc()
{
    oscRx.disconnect();
    oscTx.disconnect();
    oscTxOk = false;

    if (! oscEnabled)
    {
        oscStatus = "OSC off";
        return;
    }

    const bool rx = oscRx.connect (oscReceivePort);
    oscTxOk = oscTx.connect (oscHost, oscSendPort);

    if (rx && oscTxOk)       oscStatus = "OSC on";
    else if (rx)             oscStatus = "OSC: gagal kirim";
    else                     oscStatus = "OSC: port terima dipakai";

    sendOscState();
}

void StageCueProcessor::sendOscState()
{
    if (! oscTxOk || songs.empty() || songs[(size_t) selSong].sections.empty())
        return;

    oscTx.send ("/stagecue/selected",
                (juce::int32) selSong, (juce::int32) selSec,
                songs[(size_t) selSong].name,
                songs[(size_t) selSong].sections[(size_t) selSec].name);

    oscTx.send ("/stagecue/playing", (juce::int32) playSong.load(), (juce::int32) playSec.load());
}

// Alamat yang dikenali:
//  /stagecue/play  /stagecue/stop  /stagecue/resume
//  /stagecue/song/next  /stagecue/song/prev  /stagecue/song/jumpnext  /stagecue/song/jumpprev  /stagecue/song/play
//  /stagecue/section/next  /stagecue/section/prev  /stagecue/section/jumpnext  /stagecue/section/jumpprev
//  /stagecue/goto <song:int> <section:int>
void StageCueProcessor::oscMessageReceived (const juce::OSCMessage& m)
{
    const auto a = m.getAddressPattern().toString();

    if      (a == "/stagecue/play")               playSelected();
    else if (a == "/stagecue/stop")               stopPlayback();
    else if (a == "/stagecue/resume")             resume();
    else if (a == "/stagecue/song/play")          playSongFirst();
    else if (a == "/stagecue/song/next")          songCue (+1);
    else if (a == "/stagecue/song/prev")          songCue (-1);
    else if (a == "/stagecue/song/jumpnext")      songJump (+1);
    else if (a == "/stagecue/song/jumpprev")      songJump (-1);
    else if (a == "/stagecue/section/next")       sectionCue (+1);
    else if (a == "/stagecue/section/prev")       sectionCue (-1);
    else if (a == "/stagecue/section/jumpnext")   sectionJump (+1);
    else if (a == "/stagecue/section/jumpprev")   sectionJump (-1);
    else if (a == "/stagecue/goto" && m.size() >= 2 && m[0].isInt32() && m[1].isInt32())
        locate (m[0].getInt32(), m[1].getInt32());
}

// ------------------------------------------------------------------ simpan / muat

juce::String StageCueProcessor::toJson() const
{
    auto* root = new juce::DynamicObject();

    juce::Array<juce::var> songArr;
    for (auto& s : songs)
    {
        auto* so = new juce::DynamicObject();
        so->setProperty ("name", s.name);
        so->setProperty ("id", s.id);

        juce::Array<juce::var> secArr;
        for (auto& c : s.sections)
        {
            auto* co = new juce::DynamicObject();
            co->setProperty ("name", c.name);
            co->setProperty ("ppq", c.startPpq);
            co->setProperty ("note", c.note);
            secArr.add (juce::var (co));
        }
        so->setProperty ("sections", secArr);
        songArr.add (juce::var (so));
    }

    root->setProperty ("songs", songArr);
    root->setProperty ("setlistName", setlistName);
    root->setProperty ("chronological", chronological);
    root->setProperty ("selSong", selSong);
    root->setProperty ("selSec", selSec);
    root->setProperty ("autoNext", autoNext);
    root->setProperty ("autoStop", autoStop);
    root->setProperty ("oscEnabled", oscEnabled);
    root->setProperty ("oscHost", oscHost);
    root->setProperty ("oscReceivePort", oscReceivePort);
    root->setProperty ("oscSendPort", oscSendPort);

    return juce::JSON::toString (juce::var (root));
}

bool StageCueProcessor::fromJson (const juce::String& text)
{
    const auto v = juce::JSON::parse (text);
    auto* arr = v["songs"].getArray();
    if (arr == nullptr)
        return false;

    std::vector<Song> parsed;
    int maxId = 0;
    for (auto& sv : *arr)
    {
        Song s;
        s.name = sv["name"].toString();
        s.id = sv.hasProperty ("id") ? (int) sv["id"] : 0;
        maxId = juce::jmax (maxId, s.id);

        if (auto* secs = sv["sections"].getArray())
            for (auto& cv : *secs)
            {
                Section c;
                c.name = cv["name"].toString();
                c.startPpq = cv.hasProperty ("ppq") ? (double) cv["ppq"] : -1.0;
                c.note = cv.hasProperty ("note") ? (int) cv["note"] : -1;
                s.sections.push_back (c);
            }

        parsed.push_back (s);
    }

    nextSongId = maxId + 1;
    for (auto& s : parsed)
        if (s.id <= 0)
            s.id = nextSongId++;

    songs = parsed;
    for (auto& s : songs)
        for (auto& c : s.sections)
            if (c.note < 0)
                c.note = freeNote();

    selSong = (int) v.getProperty ("selSong", 0);
    selSec = (int) v.getProperty ("selSec", 0);
    setlistName = v.getProperty ("setlistName", "Setlist").toString();
    chronological = (bool) v.getProperty ("chronological", false);
    autoNext = (bool) v.getProperty ("autoNext", autoNext);
    autoStop = (bool) v.getProperty ("autoStop", autoStop);
    oscEnabled = (bool) v.getProperty ("oscEnabled", oscEnabled);
    oscHost = v.getProperty ("oscHost", oscHost).toString();
    oscReceivePort = (int) v.getProperty ("oscReceivePort", oscReceivePort);
    oscSendPort = (int) v.getProperty ("oscSendPort", oscSendPort);

    clampSel();
    loopNote = (! songs.empty() && ! songs[(size_t) selSong].sections.empty())
                   ? songs[(size_t) selSong].sections[(size_t) selSec].note : -1;
    return true;
}

void StageCueProcessor::getStateInformation (juce::MemoryBlock& dest)
{
    juce::MemoryOutputStream out (dest, false);
    out.writeString (toJson());
}

void StageCueProcessor::setStateInformation (const void* data, int size)
{
    juce::MemoryInputStream in (data, (size_t) size, false);
    if (fromJson (in.readString()))
    {
        applyOsc();
        changed();
    }
}

juce::AudioProcessorEditor* StageCueProcessor::createEditor()
{
    return new StageCueEditor (*this);
}

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new StageCueProcessor();
}
