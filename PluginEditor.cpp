#include "PluginEditor.h"

namespace
{
    void style (juce::TextButton& b, juce::Colour base, juce::Colour text)
    {
        b.setColour (juce::TextButton::buttonColourId, base);
        b.setColour (juce::TextButton::textColourOffId, text);
        b.setColour (juce::TextButton::textColourOnId, pal::white);
    }

    void label (juce::Label& l, const juce::String& text, juce::Colour colour,
                juce::Justification j = juce::Justification::centred)
    {
        l.setText (text, juce::dontSendNotification);
        l.setColour (juce::Label::textColourId, colour);
        l.setJustificationType (j);
    }
}

StageCueEditor::StageCueEditor (StageCueProcessor& p)
    : AudioProcessorEditor (&p), proc (p)
{
    setLookAndFeel (&laf);

    // ---------------- daftar ----------------
    songModel.count   = [this] { return (int) proc.songs.size(); };
    songModel.text    = [this] (int r) { return r < (int) proc.songs.size() ? proc.songs[(size_t) r].name : juce::String(); };
    songModel.playing = [this] (int r) { return proc.playSong.load() == r; };
    songModel.onFocus = [this] { secFocus = false; };
    songModel.onSelect = [this] (int r) { if (! updating) { secFocus = false; proc.cue (r, 0); } };
    songModel.onDouble = [this] (int r) { proc.locate (r, 0); };

    secModel.showInfo = true;
    secModel.count = [this]
    {
        return proc.songs.empty() ? 0 : (int) proc.songs[(size_t) proc.selSong].sections.size();
    };
    secModel.text = [this] (int r)
    {
        return validSec (r) ? proc.songs[(size_t) proc.selSong].sections[(size_t) r].name : juce::String();
    };
    secModel.info = [this] (int r) -> juce::String
    {
        if (! validSec (r))
            return {};
        auto& c = proc.songs[(size_t) proc.selSong].sections[(size_t) r];
        const auto note = juce::MidiMessage::getMidiNoteName (c.note, true, true, 3);
        const juce::String bar = c.startPpq >= 0.0 ? "bar " + juce::String (proc.barOf (c.startPpq))
                                                   : juce::String ("--");
        return note + "  |  " + bar;
    };
    secModel.playing = [this] (int r)
    {
        return proc.playSong.load() == proc.selSong && proc.playSec.load() == r;
    };
    secModel.onFocus  = [this] { secFocus = true; };
    secModel.onSelect = [this] (int r) { if (! updating) { secFocus = true; proc.cue (proc.selSong, r); } };
    secModel.onDouble = [this] (int r) { proc.locate (proc.selSong, r); };

    for (auto* l : { &songList, &secList })
    {
        l->setOutlineThickness (1);
        l->setColour (juce::ListBox::outlineColourId, pal::purple);
    }
    songList.setModel (&songModel);
    secList.setModel (&secModel);

    // ---------------- label ----------------
    label (titleLbl, "STAGECUE", pal::white, juce::Justification::centredLeft);
    label (listHdr, "LIST CONTROL", pal::purple);
    label (songCtlHdr, "SONG CONTROL", pal::purple);
    label (secCtlHdr, "SECTION CONTROL", pal::purple);
    label (nowLbl, "NOW PLAYING:", pal::white);
    label (nowName, "--", pal::red);
    label (setlistLbl, proc.setlistName, pal::purple);
    label (secSelLbl, "SECTION SELECTED", pal::white);
    label (secName, "--", pal::purple);
    label (status, {}, juce::Colour (0xff9a9ad0));

    setlistLbl.setEditable (false, true, false);
    setlistLbl.onTextChange = [this]
    {
        const auto t = setlistLbl.getText().trim();
        if (t.isNotEmpty())
            proc.setlistName = t;
    };

    // ---------------- gaya tombol ----------------
    for (auto* b : { &songPlay, &secPlay, &upBtn, &downBtn, &resumeBtn, &loopBtn, &captureBtn,
                     &autoNextBtn, &autoStopBtn, &oscBtn })
        style (*b, pal::purple, pal::purple);
    for (auto* b : { &loadBtn, &saveBtn, &songNext, &songPrev, &songJPrev, &songJNext,
                     &secPrev, &secNext, &secJPrev, &secJNext, &addBtn, &renameBtn, &deleteBtn })
        style (*b, pal::white, pal::white);
    style (stopBtn, pal::red, pal::red);
    style (hideBtn, pal::purple, pal::white);
    hideBtn.setToggleState (true, juce::dontSendNotification);   // selalu terisi penuh, seperti acuan

    for (auto* b : { &loopBtn, &autoNextBtn, &autoStopBtn, &oscBtn })
        b->setClickingTogglesState (true);

    // ---------------- aksi ----------------
    loadBtn.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser> ("Muat setlist",
                      juce::File::getSpecialLocation (juce::File::userDocumentsDirectory), "*.json");
        juce::Component::SafePointer<StageCueEditor> safe (this);
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                              [safe] (const juce::FileChooser& fc)
        {
            auto f = fc.getResult();
            if (safe != nullptr && f != juce::File() && safe->proc.fromJson (f.loadFileAsString()))
            {
                safe->proc.setlistName = f.getFileNameWithoutExtension();
                safe->proc.applyOsc();
                safe->proc.cue (safe->proc.selSong, safe->proc.selSec);
            }
        });
    };

    saveBtn.onClick = [this]
    {
        chooser = std::make_unique<juce::FileChooser> ("Simpan setlist",
                      juce::File::getSpecialLocation (juce::File::userDocumentsDirectory)
                          .getChildFile (proc.setlistName + ".json"),
                      "*.json");
        juce::Component::SafePointer<StageCueEditor> safe (this);
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::warnAboutOverwriting,
                              [safe] (const juce::FileChooser& fc)
        {
            auto f = fc.getResult();
            if (safe != nullptr && f != juce::File())
            {
                safe->proc.setlistName = f.getFileNameWithoutExtension();
                f.replaceWithText (safe->proc.toJson());
                safe->refresh();
            }
        });
    };

    orderBox.addItem ("Custom", 1);
    orderBox.addItem ("Chronological", 2);
    orderBox.onChange = [this] { proc.setChronological (orderBox.getSelectedId() == 2); };

    upBtn.onClick   = [this] { if (secFocus) proc.moveSection (-1); else proc.moveSong (-1); };
    downBtn.onClick = [this] { if (secFocus) proc.moveSection (+1); else proc.moveSong (+1); };

    addBtn.onClick = [this]
    {
        if (secFocus)
            askName ("Tambah section", {}, [this] (juce::String n) { proc.addSection (proc.selSong, n); });
        else
            askName ("Tambah lagu", {}, [this] (juce::String n) { proc.addSong (n); });
    };

    renameBtn.onClick = [this]
    {
        if (proc.songs.empty())
            return;
        if (secFocus && validSec (proc.selSec))
            askName ("Ubah nama section", proc.songs[(size_t) proc.selSong].sections[(size_t) proc.selSec].name,
                     [this] (juce::String n) { proc.renameSection (proc.selSong, proc.selSec, n); });
        else if (! secFocus)
            askName ("Ubah nama lagu", proc.songs[(size_t) proc.selSong].name,
                     [this] (juce::String n) { proc.renameSong (proc.selSong, n); });
    };

    deleteBtn.onClick = [this]
    {
        if (proc.songs.empty())
            return;
        juce::Component::SafePointer<StageCueEditor> safe (this);
        auto opts = juce::MessageBoxOptions::makeOptionsOkCancel (
            juce::MessageBoxIconType::WarningIcon, "Hapus",
            secFocus ? "Hapus section ini?" : "Hapus lagu ini beserta semua section-nya?",
            "Hapus", "Batal", this);
        juce::AlertWindow::showAsync (opts, [safe] (int result)
        {
            if (safe == nullptr || result != 1)
                return;
            if (safe->secFocus)
                safe->proc.removeSection (safe->proc.selSong, safe->proc.selSec);
            else
                safe->proc.removeSong (safe->proc.selSong);
        });
    };

    captureBtn.onClick = [this] { proc.captureSection(); };

    songPlay.onClick  = [this] { proc.playSongFirst(); };
    songPrev.onClick  = [this] { proc.songCue (-1); };
    songNext.onClick  = [this] { proc.songCue (+1); };
    songJPrev.onClick = [this] { proc.songJump (-1); };
    songJNext.onClick = [this] { proc.songJump (+1); };

    secPlay.onClick  = [this] { proc.playSelected(); };
    secPrev.onClick  = [this] { proc.sectionCue (-1); };
    secNext.onClick  = [this] { proc.sectionCue (+1); };
    secJPrev.onClick = [this] { proc.sectionJump (-1); };
    secJNext.onClick = [this] { proc.sectionJump (+1); };

    hideBtn.onClick = [this]
    {
        showSections = ! showSections;
        hideBtn.setButtonText (showSections ? "HIDE" : "SHOW");
        resized();
        refresh();
    };

    stopBtn.onClick   = [this] { proc.stopPlayback(); };
    resumeBtn.onClick = [this] { proc.resume(); };
    loopBtn.onClick   = [this] { proc.setLoop (loopBtn.getToggleState()); };

    autoNextBtn.onClick = [this] { proc.autoNext = autoNextBtn.getToggleState(); };
    autoStopBtn.onClick = [this] { proc.autoStop = autoStopBtn.getToggleState(); };
    oscBtn.onClick      = [this] { proc.oscEnabled = oscBtn.getToggleState(); applyOscFields(); };

    // ---------------- OSC ----------------
    hostEd.setText (proc.oscHost, false);
    rxEd.setText (juce::String (proc.oscReceivePort), false);
    txEd.setText (juce::String (proc.oscSendPort), false);
    hostEd.setTextToShowWhenEmpty ("Host", juce::Colours::grey);
    rxEd.setTextToShowWhenEmpty ("Receive", juce::Colours::grey);
    txEd.setTextToShowWhenEmpty ("Send", juce::Colours::grey);
    rxEd.setInputRestrictions (5, "0123456789");
    txEd.setInputRestrictions (5, "0123456789");
    for (auto* e : { &hostEd, &rxEd, &txEd })
    {
        e->onReturnKey = [this] { applyOscFields(); };
        e->onFocusLost = [this] { applyOscFields(); };
    }

    // ---------------- port MIDI ----------------
    midiBox.setTextWhenNothingSelected ("MIDI out");
    fillMidiMenu();
    midiBox.onChange = [this]
    {
        const int id = midiBox.getSelectedId();
        juce::String ident;
        if (id >= 2)
            ident = juce::MidiOutput::getAvailableDevices()[id - 2].identifier;
        proc.selectMidiOutput (ident);
        refresh();
    };

    for (auto* c : std::initializer_list<juce::Component*> {
             &songList, &secList, &titleLbl, &listHdr, &songCtlHdr, &secCtlHdr, &nowLbl, &nowName,
             &setlistLbl, &secSelLbl, &secName, &status, &orderBox, &midiBox,
             &loadBtn, &saveBtn, &upBtn, &downBtn,
             &songPlay, &songNext, &songPrev, &songJPrev, &songJNext,
             &secPlay, &secPrev, &secNext, &secJPrev, &secJNext, &hideBtn,
             &stopBtn, &resumeBtn, &loopBtn,
             &addBtn, &renameBtn, &deleteBtn, &captureBtn,
             &autoNextBtn, &autoStopBtn, &oscBtn, &hostEd, &rxEd, &txEd })
        addAndMakeVisible (c);

    proc.onChanged = [this] { refresh(); };

    constrainer.setFixedAspectRatio ((double) refW / (double) refH);
    constrainer.setSizeLimits (390, 626, 1300, 2087);
    setConstrainer (&constrainer);
    setResizable (true, true);
    setSize ((int) refW, (int) refH);

    refresh();
    startTimerHz (10);
}

StageCueEditor::~StageCueEditor()
{
    stopTimer();
    proc.onChanged = nullptr;
    setLookAndFeel (nullptr);
}

bool StageCueEditor::validSec (int row) const
{
    return ! proc.songs.empty() && row >= 0
        && row < (int) proc.songs[(size_t) proc.selSong].sections.size();
}

void StageCueEditor::askName (const juce::String& title, const juce::String& initial,
                              std::function<void (juce::String)> done)
{
    auto* w = new juce::AlertWindow (title, "Nama:", juce::MessageBoxIconType::NoIcon);
    w->addTextEditor ("name", initial);
    w->addButton ("OK", 1, juce::KeyPress (juce::KeyPress::returnKey));
    w->addButton ("Batal", 0, juce::KeyPress (juce::KeyPress::escapeKey));

    juce::Component::SafePointer<StageCueEditor> safe (this);
    w->enterModalState (true, juce::ModalCallbackFunction::create ([safe, w, done] (int result)
    {
        if (safe != nullptr && result == 1)
        {
            const auto t = w->getTextEditorContents ("name").trim();
            if (t.isNotEmpty())
                done (t);
        }
    }), true);
}

void StageCueEditor::applyOscFields()
{
    proc.oscHost = hostEd.getText().trim();
    proc.oscReceivePort = rxEd.getText().getIntValue();
    proc.oscSendPort = txEd.getText().getIntValue();
    proc.applyOsc();
    refresh();
}

void StageCueEditor::fillMidiMenu()
{
    midiBox.clear (juce::dontSendNotification);
    midiBox.addItem ("Port virtual (Mac)", 1);

    auto devs = juce::MidiOutput::getAvailableDevices();
    for (int i = 0; i < devs.size(); ++i)
        midiBox.addItem (devs[i].name, i + 2);

    if (auto* o = proc.getMidiOutput())
    {
        if (o->getName() == "StageCue")
            midiBox.setSelectedId (1, juce::dontSendNotification);
        else
            for (int i = 0; i < devs.size(); ++i)
                if (devs[i].name == o->getName())
                    midiBox.setSelectedId (i + 2, juce::dontSendNotification);
    }
}

void StageCueEditor::timerCallback()
{
    const auto midi = proc.getMidiOutput() != nullptr ? "MIDI: " + proc.getMidiOutput()->getName()
                                                      : juce::String ("MIDI: pilih port");
    status.setText (midi + "  |  " + proc.oscStatus, juce::dontSendNotification);

    if (proc.playSong.load() != lastPlaySong || proc.playSec.load() != lastPlaySec
        || proc.posSong.load() != lastPosSong || proc.posSec.load() != lastPosSec
        || proc.hostPlaying.load() != lastHostPlaying)
        refresh();
}

void StageCueEditor::refresh()
{
    updating = true;
    songList.updateContent();
    secList.updateContent();
    songList.selectRow (proc.selSong);
    secList.selectRow (proc.selSec);
    songList.repaint();
    secList.repaint();
    updating = false;

    lastPlaySong = proc.playSong.load();
    lastPlaySec = proc.playSec.load();
    lastPosSong = proc.posSong.load();
    lastPosSec = proc.posSec.load();
    lastHostPlaying = proc.hostPlaying.load();

    // NOW PLAYING: ungu saat memutar, merah saat berhenti / dijeda.
    bool shown = false;
    if (lastPosSong >= 0 && lastPosSong < (int) proc.songs.size()
        && lastPosSec >= 0 && lastPosSec < (int) proc.songs[(size_t) lastPosSong].sections.size())
    {
        const auto& s = proc.songs[(size_t) lastPosSong];
        const auto& secNameStr = s.sections[(size_t) lastPosSec].name;
        if (! secNameStr.startsWithChar ('!'))
        {
            nowName.setText (s.name + "  /  " + secNameStr, juce::dontSendNotification);
            shown = true;
        }
    }
    if (! shown)
        nowName.setText ("--", juce::dontSendNotification);
    nowName.setColour (juce::Label::textColourId, (shown && lastHostPlaying) ? pal::purple : pal::red);

    const bool hasSecs = ! proc.songs.empty() && ! proc.songs[(size_t) proc.selSong].sections.empty();
    secName.setText (validSec (proc.selSec) ? proc.songs[(size_t) proc.selSong].sections[(size_t) proc.selSec].name
                                            : juce::String ("--"),
                     juce::dontSendNotification);
    for (auto* b : { &secPlay, &secPrev, &secNext, &secJPrev, &secJNext, &captureBtn })
        b->setEnabled (hasSecs);

    upBtn.setEnabled (! proc.chronological);
    downBtn.setEnabled (! proc.chronological);
    orderBox.setSelectedId (proc.chronological ? 2 : 1, juce::dontSendNotification);
    if (! setlistLbl.isBeingEdited())
        setlistLbl.setText (proc.setlistName, juce::dontSendNotification);

    loopBtn.setToggleState (proc.loopOn, juce::dontSendNotification);
    autoNextBtn.setToggleState (proc.autoNext, juce::dontSendNotification);
    autoStopBtn.setToggleState (proc.autoStop, juce::dontSendNotification);
    oscBtn.setToggleState (proc.oscEnabled, juce::dontSendNotification);

    repaint();
}

void StageCueEditor::paint (juce::Graphics& g)
{
    g.fillAll (pal::bg);

    auto box = [&] (float x, float y, float w, float h)
    {
        g.setColour (pal::panel);
        g.fillRoundedRectangle (x * scale, y * scale, w * scale, h * scale, 8.0f * scale);
    };

    box (412.0f, 11.0f, 216.0f, 241.0f);     // LIST CONTROL
    box (412.0f, 259.0f, 216.0f, 239.0f);    // SONG CONTROL
    box (412.5f, 508.0f, 214.0f, 305.0f);    // SECTION CONTROL
    box (20.5f, 744.0f, 367.5f, 68.0f);      // NOW PLAYING

    g.setColour (juce::Colour (0xff1d1d33));
    g.drawHorizontalLine ((int) (894.0f * scale), 22.0f * scale, 628.0f * scale);
}

void StageCueEditor::resized()
{
    const float s = (float) getWidth() / refW;
    scale = s;
    songModel.scale = secModel.scale = s;

    auto R = [s] (float x, float y, float w, float h)
    {
        return juce::Rectangle<int> (juce::roundToInt (x * s), juce::roundToInt (y * s),
                                     juce::roundToInt (w * s), juce::roundToInt (h * s));
    };
    auto fh = [s] (juce::Label& l, float h) { l.setFont (l.getFont().withHeight (h * s)); };

    const int rowH = juce::jmax (14, juce::roundToInt (44.0f * s));
    songList.setRowHeight (rowH);
    secList.setRowHeight (rowH);

    // ---- kiri ----
    titleLbl.setBounds (R (22, 14, 300, 56));
    fh (titleLbl, 34);

    if (showSections)
    {
        songList.setBounds (R (22, 86, 366, 390));
        secList.setBounds (R (22, 486, 366, 248));
        secList.setVisible (true);
    }
    else
    {
        songList.setBounds (R (22, 86, 366, 648));
        secList.setVisible (false);
    }

    nowLbl.setBounds (R (22, 746, 366, 22));
    fh (nowLbl, 15);
    nowName.setBounds (R (22, 768, 366, 42));
    fh (nowName, 26);

    stopBtn.setBounds (R (23, 821, 173, 67));
    resumeBtn.setBounds (R (214, 821, 173, 68));
    loopBtn.setBounds (R (411, 821, 219, 68));

    // ---- kanan: LIST CONTROL ----
    listHdr.setBounds (R (422, 18, 196, 28));
    fh (listHdr, 17);
    orderBox.setBounds (R (422, 54, 195, 24));
    setlistLbl.setBounds (R (424, 83, 193, 28));
    fh (setlistLbl, 16);
    loadBtn.setBounds (R (424, 116, 81, 31));
    saveBtn.setBounds (R (538, 116, 80, 31));
    upBtn.setBounds (R (424, 161, 193, 36));
    downBtn.setBounds (R (424, 206, 192, 36));

    // ---- kanan: SONG CONTROL ----
    songCtlHdr.setBounds (R (422, 267, 196, 29));
    fh (songCtlHdr, 17);
    songPlay.setBounds (R (452, 304, 137, 46));
    songNext.setBounds (R (452, 356, 137, 46));
    songPrev.setBounds (R (452, 407, 137, 46));
    songJPrev.setBounds (R (431, 457, 73, 31));
    songJNext.setBounds (R (536, 457, 73, 31));

    // ---- kanan: SECTION CONTROL ----
    secCtlHdr.setBounds (R (423, 515, 196, 28));
    fh (secCtlHdr, 16);
    secSelLbl.setBounds (R (422, 550, 196, 24));
    fh (secSelLbl, 12);
    secName.setBounds (R (422, 574, 196, 34));
    fh (secName, 19);
    secPlay.setBounds (R (461, 620, 116, 42));
    secPrev.setBounds (R (421, 669, 93, 34));
    secNext.setBounds (R (525, 669, 93, 34));
    secJPrev.setBounds (R (422, 714, 91, 35));
    secJNext.setBounds (R (525, 714, 93, 34));
    hideBtn.setBounds (R (429, 762, 182, 42));

    // ---- bawah: tambahan StageCue ----
    addBtn.setBounds (R (22, 904, 144, 40));
    renameBtn.setBounds (R (176, 904, 144, 40));
    deleteBtn.setBounds (R (330, 904, 144, 40));
    captureBtn.setBounds (R (484, 904, 144, 40));

    autoNextBtn.setBounds (R (22, 952, 144, 40));
    autoStopBtn.setBounds (R (176, 952, 144, 40));
    oscBtn.setBounds (R (330, 952, 144, 40));
    midiBox.setBounds (R (484, 952, 144, 40));

    hostEd.setBounds (R (22, 1000, 196, 30));
    rxEd.setBounds (R (228, 1000, 86, 30));
    txEd.setBounds (R (324, 1000, 86, 30));
    status.setBounds (R (420, 1000, 208, 30));
    fh (status, 12);
}
