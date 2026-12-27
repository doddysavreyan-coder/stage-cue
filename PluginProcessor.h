#pragma once
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_osc/juce_osc.h>
#include <atomic>
#include <functional>
#include <vector>

struct Section
{
    juce::String name;
    double startPpq = -1.0;   // posisi mulai (quarter note) dari tombol CAPTURE; -1 = belum diset
    int note = 36;            // note MIDI untuk "locate" ke section ini (tetap, tidak ikut urutan)
};

struct Song
{
    juce::String name;
    int id = 0;               // id tetap, dipakai untuk mengikuti pilihan saat daftar diurutkan ulang
    std::vector<Section> sections;
};

// StageCue v3: setlist manager untuk Studio One, tata letak mengikuti The Playlister.
//
// Plugin efek (audio lewat apa adanya) yang
//  - menyimpan daftar lagu + section sendiri,
//  - membaca posisi playhead host (NOW PLAYING, Auto Stop, Auto Next, Auto Loop),
//  - mengirim MIDI note ke port MIDI supaya Studio One melompat ke marker / Play / Stop,
//  - bisa dikontrol lewat OSC.
//
// Peta note (channel 16): locate ke section = note milik section itu (ditampilkan di daftar),
// Play = note 24, Stop = note 25.
// Section bernama "!STOP" menandai titik berhenti sebuah lagu.
class StageCueProcessor : public juce::AudioProcessor,
                          private juce::OSCReceiver::Listener<juce::OSCReceiver::MessageLoopCallback>
{
public:
    static constexpr int baseNote = 36, playNote = 24, stopNote = 25, midiChannel = 16;
    static constexpr int loopCueNote = 26;       // note di piano roll: "ulangi section ini"

    StageCueProcessor();
    ~StageCueProcessor() override;

    // ---- Data ----
    std::vector<Song> songs;
    int selSong = 0, selSec = 0;                 // yang sedang di-cue (dipilih)
    bool autoNext = true, autoStop = true, loopOn = false;
    bool chronological = false;                  // false = urutan Custom, true = urut posisi di timeline
    juce::String setlistName { "Setlist" };

    bool oscEnabled = false;
    juce::String oscHost { "127.0.0.1" };
    int oscReceivePort = 8083, oscSendPort = 8075;
    juce::String oscStatus { "OSC off" };

    // Diisi thread audio / timer, dibaca thread UI
    std::atomic<bool> hostPlaying { false };
    std::atomic<double> hostPpq { 0.0 };
    std::atomic<double> hostBpm { 120.0 };
    std::atomic<int> tsNum { 4 }, tsDen { 4 };
    std::atomic<int> playSong { -1 }, playSec { -1 };   // section di bawah playhead, hanya saat playing
    std::atomic<int> posSong { -1 }, posSec { -1 };     // section di bawah playhead, juga saat berhenti

    std::function<void()> onChanged;                    // dipanggil di thread UI

    int barOf (double ppq) const;

    // ---- Edit daftar ----
    void addSong (const juce::String& name);
    void addSection (int song, const juce::String& name);
    void renameSong (int song, const juce::String& name);
    void renameSection (int song, int sec, const juce::String& name);
    void removeSong (int song);
    void removeSection (int song, int sec);
    void moveSong (int dir);                            // hanya mode Custom
    void moveSection (int dir);                         // hanya mode Custom
    void captureSection();                              // simpan posisi playhead ke section terpilih
    void setChronological (bool on);

    // ---- Navigasi & transport ----
    void cue (int song, int sec);                       // pilih saja (tanpa MIDI)
    void locate (int song, int sec);                    // pilih + kirim note locate
    void playSelected();                                // locate section terpilih + Play
    void playSongFirst();                               // locate section pertama lagu terpilih + Play
    void resume();                                      // Play tanpa locate
    void stopPlayback();
    void songCue (int dir);                             // PREV / NEXT: hanya memilih
    void songJump (int dir);                            // Jump: memilih lalu langsung memutar
    void sectionCue (int dir);
    void sectionJump (int dir);
    void setLoop (bool on);

    // ---- Simpan / muat ----
    juce::String toJson() const;
    bool fromJson (const juce::String& text);

    // ---- MIDI & OSC ----
    bool selectMidiOutput (const juce::String& identifier);   // "" = port virtual (Mac/Linux)
    juce::MidiOutput* getMidiOutput() const { return midiOut.get(); }
    void applyOsc();

    // ---- AudioProcessor ----
    const juce::String getName() const override { return "StageCue"; }
    void prepareToPlay (double, int) override {}
    void releaseResources() override {}
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    bool isBusesLayoutSupported (const BusesLayout& l) const override
    {
        return l.getMainOutputChannelSet() == l.getMainInputChannelSet()
            && ! l.getMainOutputChannelSet().isDisabled();
    }
    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return true; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock& dest) override;
    void setStateInformation (const void* data, int size) override;

private:
    struct Ticker : juce::Timer
    {
        std::function<void()> fn;
        void timerCallback() override { if (fn) fn(); }
    };

    int freeNote() const;
    void clampSel();
    void applyOrder();
    void changed();
    void sendNote (int note);
    void noteTick();
    void tick();
    void handleStop (int song);
    void sendOscState();
    static bool isStopName (const juce::String& n) { return n.trim().equalsIgnoreCase ("!STOP"); }
    void oscMessageReceived (const juce::OSCMessage&) override;

    std::unique_ptr<juce::MidiOutput> midiOut;
    juce::Array<int> queue;
    int noteIsOn = -1;
    Ticker noteTimer, tickTimer;

    int nextSongId = 1;
    // Note cue dari piano roll: diisi thread audio, dibaca timer.
    struct CueEvent { int note; double ppq; };
    juce::AbstractFifo cueFifo { 256 };
    CueEvent cueBuf[256] {};
    double lastStopPpq = -1.0;                          // supaya satu !STOP tidak diproses dua kali
    void readCues();
    double prevPpq = 0.0;                               // posisi pada tick sebelumnya
    bool prevPlaying = false;
    int loopNote = -1;                                  // note milik section yang di-loop
    bool loopFired = false;

    juce::OSCReceiver oscRx;
    juce::OSCSender oscTx;
    bool oscTxOk = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StageCueProcessor)
};
