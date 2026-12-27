#pragma once
#include "PluginProcessor.h"

// Warna diambil dari patch acuan (nilai RGB).
namespace pal
{
    inline const juce::Colour purple { 0xff8a5cf5 };
    inline const juce::Colour red    { 0xffd51364 };
    inline const juce::Colour white  { 0xfffffefe };
    inline const juce::Colour panel  { 0xff171719 };
    inline const juce::Colour bg     { 0xff050505 };
    inline const juce::Colour rowSel { 0xffdcd3ff };
}

// Tombol berbentuk pil: isi gelap, garis tepi berwarna; kalau toggle menyala, terisi penuh.
struct StageLnF : juce::LookAndFeel_V4
{
    StageLnF()
    {
        setColour (juce::TextButton::buttonColourId, pal::purple);
        setColour (juce::TextButton::textColourOffId, pal::white);
        setColour (juce::TextButton::textColourOnId, pal::white);
        setColour (juce::ComboBox::backgroundColourId, juce::Colour (0xff0a0a0c));
        setColour (juce::ComboBox::outlineColourId, pal::purple);
        setColour (juce::ComboBox::textColourId, pal::purple);
        setColour (juce::ComboBox::arrowColourId, pal::purple);
        setColour (juce::TextEditor::backgroundColourId, juce::Colour (0xff0a0a0c));
        setColour (juce::TextEditor::outlineColourId, pal::purple);
        setColour (juce::TextEditor::focusedOutlineColourId, pal::white);
        setColour (juce::TextEditor::textColourId, pal::white);
        setColour (juce::Label::textColourId, pal::white);
        setColour (juce::ListBox::backgroundColourId, juce::Colours::black);
        setColour (juce::PopupMenu::backgroundColourId, juce::Colour (0xff0a0a0c));
        setColour (juce::PopupMenu::textColourId, pal::purple);
    }

    juce::Font getTextButtonFont (juce::TextButton& b, int) override
    {
        return juce::LookAndFeel_V4::getTextButtonFont (b, b.getHeight())
                   .withHeight ((float) b.getHeight() * 0.42f);
    }

    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour& base,
                               bool over, bool down) override
    {
        auto r = b.getLocalBounds().toFloat().reduced (1.5f);
        const float corner = r.getHeight() * 0.5f;

        if (b.getToggleState())
            g.setColour (base);
        else
            g.setColour (juce::Colour (0xff0a0a0c).brighter (down ? 0.35f : over ? 0.15f : 0.0f));
        g.fillRoundedRectangle (r, corner);

        g.setColour (base);
        g.drawRoundedRectangle (r, corner, 2.0f);
    }
};

class StageCueEditor : public juce::AudioProcessorEditor,
                       private juce::Timer
{
public:
    explicit StageCueEditor (StageCueProcessor&);
    ~StageCueEditor() override;

    void paint (juce::Graphics&) override;
    void resized() override;

private:
    // Semua koordinat tata letak memakai ukuran acuan 650 x 1044, lalu dikalikan 'scale'.
    static constexpr float refW = 650.0f, refH = 1044.0f;

    struct ListModel : juce::ListBoxModel
    {
        float scale = 1.0f;
        bool showInfo = false;
        std::function<int()> count;
        std::function<juce::String (int)> text, info;
        std::function<bool (int)> playing;
        std::function<void (int)> onSelect, onDouble;
        std::function<void()> onFocus;

        int getNumRows() override { return count(); }

        void paintListBoxItem (int row, juce::Graphics& g, int w, int h, bool sel) override
        {
            if (row < 0 || row >= count())
                return;

            g.fillAll (sel ? pal::rowSel : juce::Colours::black);
            g.setColour (juce::Colour (0xff15151f));
            g.drawHorizontalLine (h - 1, 0.0f, (float) w);

            const auto name = text (row);
            const bool isStop = name.startsWithChar ('!');
            const int left = (int) (34.0f * scale);
            const int infoW = showInfo ? (int) (150.0f * scale) : 0;

            g.setColour (isStop ? pal::red : sel ? juce::Colour (0xff6a3cf0) : pal::purple);
            g.setFont (26.0f * scale);
            g.drawText (name, left, 0, juce::jmax (10, w - left - infoW), h, juce::Justification::centredLeft);

            if (showInfo)
            {
                g.setColour (sel ? juce::Colour (0xff6a5ab0) : juce::Colour (0xff8a84b8));
                g.setFont (15.0f * scale);
                g.drawText (info (row), w - infoW, 0, infoW - (int) (8.0f * scale), h, juce::Justification::centredRight);
            }

            if (playing (row))
            {
                juce::Path p;
                const float cy = (float) h * 0.5f, x = 10.0f * scale, a = 9.0f * scale;
                p.addTriangle (x, cy - a, x, cy + a, x + 1.7f * a, cy);
                g.setColour (sel ? juce::Colour (0xff6a3cf0) : juce::Colour (0xff5abe5c));
                g.fillPath (p);
            }
        }

        void selectedRowsChanged (int lastRow) override { if (lastRow >= 0 && onSelect) onSelect (lastRow); }
        void listBoxItemClicked (int, const juce::MouseEvent&) override { if (onFocus) onFocus(); }
        void listBoxItemDoubleClicked (int row, const juce::MouseEvent&) override { if (onDouble) onDouble (row); }
    };

    void timerCallback() override;
    void refresh();
    void fillMidiMenu();
    bool validSec (int row) const;
    void askName (const juce::String& title, const juce::String& initial, std::function<void (juce::String)> done);
    void applyOscFields();

    StageCueProcessor& proc;
    StageLnF laf;
    juce::ComponentBoundsConstrainer constrainer;

    ListModel songModel, secModel;
    juce::ListBox songList, secList;

    juce::Label titleLbl, listHdr, songCtlHdr, secCtlHdr, nowLbl, nowName,
                setlistLbl, secSelLbl, secName, status;

    juce::ComboBox orderBox, midiBox;

    juce::TextButton loadBtn { "Load" }, saveBtn { "Save" },
                     upBtn { "Move Up" }, downBtn { "Move Down" },
                     songPlay { "PLAY" }, songNext { "NEXT" }, songPrev { "PREV" },
                     songJPrev { "Jump prev" }, songJNext { "Jump next" },
                     secPlay { "PLAY" }, secPrev { "PREV" }, secNext { "NEXT" },
                     secJPrev { "Jump prev" }, secJNext { "Jump next" },
                     hideBtn { "HIDE" },
                     stopBtn { "STOP" }, resumeBtn { "RESUME" }, loopBtn { "AUTO LOOP" },
                     addBtn { "ADD" }, renameBtn { "RENAME" }, deleteBtn { "DELETE" }, captureBtn { "CAPTURE" },
                     autoNextBtn { "AUTO NEXT" }, autoStopBtn { "AUTO STOP" }, oscBtn { "OSC" };

    juce::TextEditor hostEd, rxEd, txEd;

    std::unique_ptr<juce::FileChooser> chooser;
    float scale = 1.0f;
    bool secFocus = false;
    bool showSections = true;
    bool updating = false;
    int lastPlaySong = -2, lastPlaySec = -2, lastPosSong = -2, lastPosSec = -2;
    bool lastHostPlaying = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (StageCueEditor)
};
