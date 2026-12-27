#include "ClipEq.h"
#include <complex>

namespace nd
{
std::array<ClipEq::Band, ClipEq::numBands> ClipEq::standard()
{
    return { { { false, 80, 0, 0.7 }, { true, 120, 0, 0.7 }, { true, 400, 0, 1 }, { true, 2500, 0, 1 }, { true, 8000, 0, 0.7 }, { false, 14000, 0, 0.7 } } };
}

ClipEq ClipEq::read (const String& text)
{
    ClipEq e;
    const auto parts = juce::StringArray::fromTokens (text, ";", {});
    if (parts.size() != numBands + 1)
        return e;
    e.on = parts[0] != "0";
    for (int i = 0; i < numBands; ++i)
    {
        const auto n = juce::StringArray::fromTokens (parts[i + 1], " ", {});
        if (n.size() != 4)
            return {};
        const auto number = [&] (int at, double low, double high) { const auto v = n[at].getDoubleValue(); return v >= low ? juce::jmin (v, high) : low; };
        e.bands[(size_t) i] = { n[0] != "0", number (1, lowest, highest), isCut (i) ? 0.0 : number (2, -most, most), number (3, 0.2, 12) };
    }
    return e;
}

String ClipEq::toText() const
{
    if (*this == ClipEq())
        return {};
    String s (on ? "1" : "0");
    for (auto& b : bands)
        s << ";" << (b.on ? "1 " : "0 ") << String (b.freq, 1) << " " << String (b.gain, 2) << " " << String (b.q, 2);
    return s;
}

bool ClipEq::works (int i) const
{
    auto& b = bands[(size_t) i];
    return b.on && (isCut (i) || std::abs (b.gain) >= 0.05);
}

bool ClipEq::doesNothing() const
{
    if (on)
        for (int i = 0; i < numBands; ++i)
            if (works (i))
                return false;
    return true;
}

juce::IIRCoefficients ClipEq::filter (int i, double rate) const
{
    using C = juce::IIRCoefficients;
    auto& b = bands[(size_t) i];
    const auto f = juce::jmin (b.freq, rate * 0.49), g = juce::Decibels::decibelsToGain (b.gain);
    switch (i)
    {
        case lowCut:        return C::makeHighPass (rate, f, b.q);
        case lowShelf:      return C::makeLowShelf (rate, f, b.q, (float) g);
        case highShelf:     return C::makeHighShelf (rate, f, b.q, (float) g);
        case highCut:       return C::makeLowPass (rate, f, b.q);
        default:            return C::makePeakFilter (rate, f, b.q, (float) g);
    }
}

double ClipEq::decibelsAt (double freq, double rate) const
{
    const auto z = std::polar (1.0, -juce::MathConstants<double>::twoPi * freq / rate);
    double sum = 0;
    for (int i = 0; i < numBands; ++i)
        if (works (i))
        {
            const auto c = filter (i, rate);
            const auto up = (double) c.coefficients[0] + z * ((double) c.coefficients[1] + z * (double) c.coefficients[2]);
            const auto down = 1.0 + z * ((double) c.coefficients[3] + z * (double) c.coefficients[4]);
            sum += juce::Decibels::gainToDecibels (std::abs (up / down), -200.0);
        }
    return sum;
}

void ClipEqualiser::prepare (double r)
{
    rate = r;
    for (auto& channel : filters)
        for (auto& f : channel)
            f.reset();
    apply();
}

void ClipEqualiser::set (const ClipEq& e)
{
    if (now == e)
        return;
    now = e;
    apply();
}

void ClipEqualiser::apply()
{
    if (rate <= 0)
        return;
    for (int i = 0; i < ClipEq::numBands; ++i)
    {
        const bool works = now.on && now.works (i);
        if (works)
            for (auto& channel : filters)
                channel[(size_t) i].setCoefficients (now.filter (i, rate));
        active[(size_t) i] = works;
    }
}

void ClipEqualiser::process (juce::AudioBuffer<float>& b, int start, int count)
{
    for (size_t i = 0; i < active.size(); ++i)
        if (active[i])
            for (int ch = 0; ch < juce::jmin (2, b.getNumChannels()); ++ch)
                filters[(size_t) ch][i].processSamples (b.getWritePointer (ch, start), count);
}
} // namespace nd
