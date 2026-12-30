#include "MidiPage.h"

using namespace juce;
using namespace nd;

namespace
{
constexpr int pageWidth = 860, rowHeight = 62, titleHeight = 44, margin = 12;

/** A number that can be typed. Enter takes it, and so does leaving it. */
struct NumberField : Label
{
    NumberField (const String& unitName, const String& tip) : unit (unitName)
    {
        setEditable (true);
        setFont (look::font (12));
        setJustificationType (Justification::centred);
        setColour (backgroundColourId, look::background);
        setColour (outlineColourId, look::dim.withAlpha (0.35f));
        setTooltip (tip);
        onTextChange = [this] { if (onNumber) onNumber (getText().retainCharacters ("-0123456789.,").replaceCharacter (',', '.').getDoubleValue()); };
    }
    void show (double v, int decimals)      { setText (String (v, decimals) + " " + unit, dontSendNotification); }
    std::function<void (double)> onNumber;
    const String unit;
};
}

class MidiPage::Row : public Component
{
public:
    Row (Session& s, bool isOutput, EngineBridge::MidiDevice d) : session (s), output (isOutput), device (std::move (d))
    {
        sync.setTooltip (output ? "TORCH leads this device: it gets the tempo of the song (MIDI Clock), also while the song stands"
                                : "TORCH takes tempo and place from this device (MIDI Clock or MIDI Timecode)");
        start.setTooltip (output ? "This device starts and stops with the song" : "This device starts and stops the song");
        start.onClick = [this] { change ([] (MidiRules& r) { r.start = ! r.start; }); };
        sync.onClick = [this]
        {
            change ([this] (MidiRules& r) { r.sync = ! r.sync; });
        };
        ms.onNumber = [this] (double v) { change ([v] (MidiRules& r) { r.offset = jlimit (-MidiRules::farthest, MidiRules::farthest, v); }); };
        samples.onNumber = [this] (double v) { change ([v, this] (MidiRules& r) { r.offset = jlimit (-MidiRules::farthest, MidiRules::farthest, v * 1000.0 / rate()); }); };
        for (auto* c : std::initializer_list<Component*> { &sync, &start, &ms, &samples })
            addAndMakeVisible (c);
        for (auto& [name, kind, tip] : std::initializer_list<std::tuple<const char*, int, const char*>> {
                 { "NOTES", MidiRules::notes, "Notes" }, { "CC", MidiRules::controls, "Controllers, pedals too" }, { "PITCH BEND", MidiRules::bend, "Pitch bend" },
                 { "AFTERTOUCH", MidiRules::aftertouch, "Aftertouch, of the whole keyboard and of single keys" }, { "PROGRAM", MidiRules::programs, "Program changes" } })
        {
            auto* b = passes.add (new look::Button (name, look::lit, String (tip) + (output ? ": lit, they go to this device" : ": lit, they come in from this device")));
            b->onClick = [this, k = kind] { change ([k] (MidiRules& r) { r.passes ^= k; }); };
            b->getProperties().set ("kind", kind);
            addAndMakeVisible (b);
        }
        refresh();
    }

    void refresh()
    {
        const auto r = session.midiRules (output, device.id);
        sync.setToggleState (r.sync, dontSendNotification);
        start.setToggleState (r.start, dontSendNotification);
        const auto taken = output ? String() : session.externalTakenBy();
        for (auto* b : { &sync, &start })
            b->setEnabled (taken.isEmpty() || b->getToggleState());
        if (std::exchange (takenBy, taken) != taken)
            repaint();
        if (! ms.isBeingEdited())           ms.show (r.offset, 1);
        if (! samples.isBeingEdited())      samples.show (std::round (r.offset * rate() / 1000), 0);
        for (auto* b : passes)
            b->setToggleState ((r.passes & (int) b->getProperties()["kind"]) != 0, dontSendNotification);
        for (auto* f : { &ms, &samples })
            f->setAlpha (r.sync || r.start ? 1.0f : 0.5f);
    }

    void paint (Graphics& g) override
    {
        g.setColour (look::dim.withAlpha (0.18f));
        g.fillRect (0, getHeight() - 1, getWidth(), 1);
        g.setColour (look::text);
        g.setFont (look::font (13));
        g.drawText (device.name, 4, 6, getWidth() - 8, 18, Justification::centredLeft);
        g.setColour (look::dim);
        g.setFont (look::font (10));
        g.drawText ("OFFSET", 166, 30, 48, 22, Justification::centredLeft);
        if (takenBy.isNotEmpty())
        {
            g.setColour (look::lit);
            g.drawText (takenBy.toUpperCase() + " HAS EXTERNAL SYNC", 200, 6, getWidth() - 208, 18, Justification::centredRight);
        }
    }

    void resized() override
    {
        sync.setBounds (4, 30, 56, 22);
        start.setBounds (64, 30, 94, 22);
        ms.setBounds (212, 30, 74, 22);
        samples.setBounds (290, 30, 96, 22);
        int x = 400;
        for (auto* b : passes)
        {
            const auto w = (int) GlyphArrangement::getStringWidth (look::font (11), b->getButtonText()) + 24;
            b->setBounds (x, 30, w, 22);
            x += w + 5;
        }
    }

private:
    Session& session;
    const bool output;
    const EngineBridge::MidiDevice device;
    look::Button sync { "SYNC", look::lit }, start { "START/STOP", look::lit };
    String takenBy;
    NumberField ms { "ms", "Moves the clock: later if positive, earlier if negative. The same as the samples beside it" },
                samples { "samples", "The same in samples of the sound card" };
    OwnedArray<look::Button> passes;

    double rate() const         { return jmax (1.0, session.engine().sampleRate()); }
    void change (const std::function<void (MidiRules&)>& f)
    {
        auto r = session.midiRules (output, device.id);
        f (r);
        session.setMidiRules (output, device.id, r);
        if (auto* page = findParentComponentOfClass<MidiPage>())
            page->timerCallback();
    }
};

void MidiPage::List::paint (Graphics& g)
{
    const auto panel = [&] (const String& title, int top, int bottom, bool empty)
    {
        look::drawPanel (g, Rectangle<int> (margin, top, getWidth() - 2 * margin, bottom - top).toFloat());
        g.setFont (look::font (12));
        g.setColour (look::lit);
        g.fillEllipse ((float) margin + 14, (float) top + 17, 6, 6);
        g.setColour (look::text);
        g.drawText (title, margin + 28, top + 10, 400, 20, Justification::left);
        if (empty)
        {
            g.setColour (look::dim);
            g.drawText ("None is connected", margin + 16, top + titleHeight, 400, 20, Justification::left);
        }
    };
    panel ("MIDI INPUTS", margin, secondAt - margin, in.isEmpty());
    panel ("MIDI OUTPUTS", secondAt, getHeight() - margin, out.isEmpty());
}

MidiPage::MidiPage (Session& s, Rectangle<int> r) : session (s), room (r)
{
    view.setViewedComponent (&list, false);
    view.setScrollBarsShown (true, false);
    view.setScrollBarThickness (8);
    addAndMakeVisible (view);
    timerCallback();
    startTimer (1000);
}

MidiPage::~MidiPage() = default;

void MidiPage::paint (Graphics& g)      { g.fillAll (look::background); }
void MidiPage::resized()                { view.setBounds (getLocalBounds()); }

/** Something may have been plugged in, and the sound card may run at another rate. */
void MidiPage::timerCallback()
{
    String now;
    for (bool output : { false, true })
        for (auto& d : session.engine().getMidiDevices (output))
            now << (int) output << d.id << d.name << "\n";
    if (std::exchange (seen, now) != now || list.getWidth() == 0)
        build();
    for (auto* rows : { &list.in, &list.out })
        for (auto* r : *rows)
            r->refresh();
}

void MidiPage::build()
{
    int y = margin;
    for (bool output : { false, true })
    {
        auto& rows = output ? list.out : list.in;
        rows.clear();
        if (output)
            list.secondAt = y;
        y += titleHeight;
        for (auto& d : session.engine().getMidiDevices (output))
        {
            auto* row = rows.add (new Row (session, output, d));
            list.addAndMakeVisible (row);
            row->setBounds (margin + 14, y, pageWidth - 2 * margin - 28, rowHeight);
            y += rowHeight;
        }
        y += (rows.isEmpty() ? 32 : 10) + margin;
    }
    list.setSize (pageWidth, y);
    list.repaint();
    setSize (pageWidth + 8, jmin (y, room.getHeight()));
    if (auto* w = getTopLevelComponent(); w != this)
        look::keepOnScreen (*w);
}
