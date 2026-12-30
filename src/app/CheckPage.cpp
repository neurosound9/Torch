#include "CheckPage.h"

using namespace juce;
using namespace nd;

namespace
{
constexpr int pageWidth = 760, headHeight = 52, rowHeight = 74, margin = 14;
constexpr int pingAt = 176, downAt = 290, upAt = 390, inputAt = 490;
}

CheckPage::CheckPage (Session& s) : session (s)
{
    measure.onClick = [this] { session.checkLines(); };
    addAndMakeVisible (measure);
    timerCallback();
    startTimer (100);
}

std::vector<int> CheckPage::people() const
{
    std::vector<int> all { 0 };
    for (auto& p : session.client().getOthers())
        all.push_back (p.id);
    return all;
}

void CheckPage::timerCallback()
{
    if (turns++ % 15 == 0)
        session.askForInputs();
    const bool busy = session.isCheckingLines();
    measure.setButtonText (busy ? "MEASURING..." : "MEASURE THE SPEED");
    measure.setEnabled (! busy && ! session.client().getOthers().empty());
    if (const int h = headHeight + rowHeight * (int) people().size() + 34; h != getHeight())
    {
        setSize (pageWidth, h);
        if (auto* w = getTopLevelComponent(); w != this)
            look::keepOnScreen (*w);
    }
    repaint();
}

void CheckPage::resized()       { measure.setBounds (margin, 12, 170, 26); }

void CheckPage::paint (Graphics& g)
{
    g.fillAll (look::background);
    g.setColour (look::dim);
    g.setFont (look::font (10));
    for (auto& [x, title] : { std::pair (pingAt, "PING TO THE HOST"), std::pair (downAt, "GETS"), std::pair (upAt, "SENDS"), std::pair (inputAt, "INPUTS OF THE SOUND CARD") })
        g.drawText (title, x + margin, headHeight - 18, 200, 14, Justification::centredLeft);
    int y = headHeight;
    for (int person : people())
    {
        paintPerson (g, { margin, y, getWidth() - 2 * margin, rowHeight - 6 }, person);
        y += rowHeight;
    }
    g.setColour (look::dim);
    g.setFont (look::font (11));
    g.drawText ("Play something: the bar of the input it arrives at moves here for everybody.", margin, y, getWidth() - 2 * margin, 24, Justification::centredLeft);
}

void CheckPage::paintPerson (Graphics& g, Rectangle<int> r, int person) const
{
    const auto* p = person == 0 ? nullptr : session.client().personCalled (person);
    const bool host = person == 0 ? session.isHosting() : p != nullptr && p->host;
    const auto name = person == 0 ? session.client().userName() : p != nullptr ? p->name : String();
    const auto health = session.healthOf (person);
    const int id = person == 0 ? session.client().myId() : person;
    g.setColour (look::panel);
    g.fillRoundedRectangle (r.toFloat(), look::corner);
    const auto text = [&] (int x, int line, int width, const String& s, Colour c, float size = 13)
    {
        g.setColour (c);
        g.setFont (look::font (size));
        g.drawText (s, r.getX() + x, r.getY() + 12 + line * 22, width, 20, Justification::centredLeft, true);
    };
    text (12, 0, pingAt - 20, name, look::person (name), 14);
    text (12, 1, pingAt - 20, String (person == 0 ? "you" : "") + (person == 0 && host ? ", " : "") + (host ? "host" : ""), look::dim, 11);

    if (host)
        text (pingAt, 0, 100, "0 ms", look::dim);
    else if (health.weak || ! health.known)
        text (pingAt, 0, 100, "NO ANSWER", look::red);
    else
    {
        text (pingAt, 0, 100, String (health.ms) + " ms", health.ms < 60 ? look::good : health.ms < 150 ? look::warn : look::red, 15);
        text (pingAt, 1, 104, health.way.isEmpty() ? String ("same network") : health.way, health.way == "RELAY" ? look::warn : look::dim, 11);
    }

    const auto* line = session.lineOf (id);
    if (host)
        text (downAt, 0, 190, "the lines of the others end here", look::dim, 11);
    else if (line == nullptr)
        text (downAt, 0, 190, "not measured yet", look::dim, 11);
    else if (line->running)
        text (downAt, 0, 190, "measuring...", look::lit, 12);
    else if (! line->result.ok)
        text (downAt, 0, 190, "the test did not get through", look::red, 11);
    else
    {
        text (downAt, 0, 98, Session::speedText (line->result.down), look::text);
        text (upAt, 0, 98, Session::speedText (line->result.up), look::text);
    }

    const auto* in = session.signalsOf (person);
    if (in == nullptr || monotonicMs() - in->at > 4000)
        return text (inputAt, 0, 220, "no answer yet", look::dim, 11);
    if (in->device.isEmpty())
        return text (inputAt, 0, 220, "NO SOUND CARD", look::red, 12);
    text (inputAt, 0, r.getWidth() - inputAt - 10, in->device + ", " + String (in->rate / 1000, 1) + " kHz", look::text, 11);
    if (in->peaks.empty())
        return text (inputAt, 1, 220, "no input is switched on", look::warn, 11);
    // a bar for each input, as many as fit
    const auto room = r.getWidth() - inputAt - 12;
    const auto w = jlimit (5, 34, room / (int) in->peaks.size());
    int x = r.getX() + inputAt;
    for (auto& [label, peak] : in->peaks)
    {
        if (x + w > r.getRight())
            break;
        const Rectangle<int> bar { x, r.getY() + 36, w - 3, w > 24 ? 14 : 24 };
        g.setColour (look::background);
        g.fillRect (bar);
        const auto db = Decibels::gainToDecibels (peak, -60.0f);
        const auto h = roundToInt (bar.getHeight() * jlimit (0.0f, 1.0f, (db + 60) / 60));
        g.setColour (peak >= 0.99f ? look::red : db > -12 ? look::warn : look::good);
        g.fillRect (bar.withTop (bar.getBottom() - h));
        if (w > 24)
        {
            g.setColour (look::dim);
            g.setFont (look::font (9));
            g.drawText (label.fromLastOccurrenceOf (" ", false, false), bar.getX() - 2, bar.getBottom(), w + 1, 12, Justification::centred);
        }
        x += w;
    }
}
