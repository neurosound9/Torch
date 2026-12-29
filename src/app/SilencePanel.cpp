#include "SilencePanel.h"

using namespace juce;
using namespace nd;

namespace
{
constexpr double even = 0.0;          ///< no middle: the slider moves evenly
constexpr int left = 14, textWidth = 96, rowHeight = 28, firstRow = 40;
}

SilencePanel::SilencePanel (Session& s, std::set<String> c) : session (s), clips (std::move (c))
{
    const auto add = [this] (Slider& slider, double low, double high, double step, double middle, double value, const String& unit, const char* tip)
    {
        slider.setSliderStyle (Slider::LinearHorizontal);
        slider.setTextBoxStyle (Slider::TextBoxRight, false, 64, 20);
        slider.setRange (low, high, step);
        if (middle > even)
            slider.setSkewFactorFromMidPoint (middle);
        slider.setTextValueSuffix (unit);
        slider.setValue (value, dontSendNotification);
        slider.setTooltip (tip);
        addAndMakeVisible (slider);
    };
    add (threshold, -90, 0, 1, even, settings.threshold, " dB", "What is quieter than this counts as silence");
    add (shortest, 20, 5000, 10, 500, settings.shortest * 1000, " ms", "Shorter pauses stay");
    add (before, 0, 500, 1, 60, settings.before * 1000, " ms", "What stays before each sound");
    add (after, 0, 2000, 1, 200, settings.after * 1000, " ms", "What stays after each sound, so that it can fade away");
    threshold.onValueChange = [this]
    {
        automatic = false;
        settings.threshold = threshold.getValue();
        work();
    };
    shortest.onValueChange = [this] { settings.shortest = shortest.getValue() / 1000; work(); };
    before.onValueChange = [this] { settings.before = before.getValue() / 1000; work(); };
    after.onValueChange = [this] { settings.after = after.getValue() / 1000; work(); };
    autoButton.onClick = [this] { automatic = true; work(); };
    cut.onClick = [this] { apply(); };
    cancel.onClick = [this] { if (onDone) onDone(); };
    for (auto* b : { &autoButton, &cut, &cancel })
        addAndMakeVisible (b);
    setSize (width, height);
    setWantsKeyboardFocus (true);
    session.addChangeListener (this);
    session.waves.addChangeListener (this);
    listen();
}

SilencePanel::~SilencePanel()       { session.waves.removeChangeListener (this); session.removeChangeListener (this); }

const std::vector<edits::Span>* SilencePanel::staysOf (const String& clip) const
{
    const auto s = sounds.find (clip);
    return s != sounds.end() && ! s->second.peaks.empty() ? &s->second.stays : nullptr;
}

/** The loudness of the clips, as soon as the overviews of their files have been made. */
void SilencePanel::listen()
{
    std::erase_if (clips, [this] (auto& id) { auto* c = session.doc().find (id); return c == nullptr || c->type != "audio"; });
    std::erase_if (sounds, [this] (auto& s) { return clips.count (s.first) == 0; });
    bool changed = false;
    for (auto& id : clips)
    {
        auto& c = *session.doc().find (id);
        const auto* wave = session.waveFor (c.str ("file"));
        if (wave == nullptr || ! wave->isReady())
            continue;
        const auto pins = warp::pinsOf (c);
        const auto from = warp::sourceAt (pins, c.num ("offset")), to = warp::sourceAt (pins, c.num ("offset") + c.num ("length"));
        const auto made = c.str ("file") + String ((int) c.num ("side")) + " " + String (from, 4) + " " + String (to, 4);
        auto& s = sounds[id];
        if (s.made == made)
            continue;
        s.made = made;
        s.from = from;
        s.step = 0.005;
        s.peaks.clear();
        const auto rate = wave->getSampleRate();
        const auto only = edits::channelOf (c, wave->getNumChannels());
        for (int i = 0; from + i * s.step < to; ++i)
        {
            float top = 0;
            for (int channel = 0; channel < wave->getNumChannels(); ++channel)
            {
                if (only >= 0 && channel != only)
                    continue;
                const auto span = wave->look (channel, (from + i * s.step) * rate, jmin (to, from + (i + 1) * s.step) * rate);
                top = jmax (top, -span.low, span.high);
            }
            s.peaks.push_back (top);
        }
        changed = true;
    }
    if (changed || says.isEmpty())
        work();
}

void SilencePanel::work()
{
    int pieces = 0;
    double gone = 0;
    auto first = true;
    for (auto& [id, s] : sounds)
    {
        auto mine = settings;
        if (automatic)
            mine.threshold = silence::suggestedThreshold (s.peaks);
        if (first && automatic && ! s.peaks.empty())
            threshold.setValue (mine.threshold, dontSendNotification);
        first = false;
        s.stays = silence::loudParts (s.peaks, s.from, s.step, mine);
        auto length = s.step * (double) s.peaks.size();
        for (auto& part : s.stays)
            length -= part.length();
        gone += jmax (0.0, length);
        pieces += (int) s.stays.size();
    }
    autoButton.setToggleState (automatic, dontSendNotification);
    const bool reading = std::any_of (clips.begin(), clips.end(), [this] (auto& id) { return staysOf (id) == nullptr; });
    says = reading ? String ("READING THE SOUND...") : String (pieces) + (pieces == 1 ? " PIECE STAYS, " : " PIECES STAY, ") + String (gone, 1) + " S GO";
    cut.setEnabled (! reading && gone > 0.001);
    repaint();
    if (onPreview)
        onPreview();
}

void SilencePanel::apply()
{
    Changes all;
    std::set<String> pieces;
    for (auto& id : clips)
        if (auto* stays = staysOf (id))
        {
            const auto c = silence::strip (session.doc(), id, *stays, &pieces);
            all.insert (all.end(), c.begin(), c.end());
        }
    auto& s = session;
    if (onDone)
        onDone();
    s.perform (all);
    s.selectClips (pieces);
}

void SilencePanel::changeListenerCallback (ChangeBroadcaster*)
{
    listen();
    if (clips.empty() && onDone)
        onDone();
}

bool SilencePanel::keyPressed (const KeyPress& k)
{
    if (k == KeyPress::escapeKey)           cancel.triggerClick();
    else if (k == KeyPress::returnKey)      cut.triggerClick();
    else                                    return false;
    return true;
}

void SilencePanel::paint (Graphics& g)
{
    look::drawPanel (g, getLocalBounds().toFloat().reduced (1), look::panel, 8);
    g.setColour (look::text);
    g.setFont (look::font (12));
    g.drawText (clips.size() > 1 ? "CUT THE SILENCE OUT OF " + String ((int) clips.size()) + " CLIPS" : String ("CUT THE SILENCE OUT"), left, 12, 240, 18, Justification::centredLeft);
    g.setColour (look::dim);
    g.setFont (look::font (10));
    const char* names[] { "THRESHOLD", "SHORTEST PAUSE", "KEEP BEFORE", "KEEP AFTER" };
    for (int i = 0; i < 4; ++i)
        g.drawText (names[i], left, firstRow + i * rowHeight, textWidth, rowHeight, Justification::centredLeft);
    g.drawText (says, left, getHeight() - 58, getWidth() - 2 * left, 16, Justification::centredLeft);
}

void SilencePanel::resized()
{
    int y = firstRow;
    for (auto* s : { &threshold, &shortest, &before, &after })
    {
        s->setBounds (left + textWidth, y + 3, getWidth() - 2 * left - textWidth, rowHeight - 6);
        y += rowHeight;
    }
    autoButton.setBounds (getWidth() - left - 54, 9, 54, 22);
    auto bottom = getLocalBounds().reduced (left, 10).removeFromBottom (26);
    cut.setBounds (bottom.removeFromRight (80));
    bottom.removeFromRight (6);
    cancel.setBounds (bottom.removeFromRight (80));
}
