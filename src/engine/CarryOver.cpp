#include "CarryOver.h"
#include "PluginState.h"

namespace nd
{
using juce::File;

namespace
{
constexpr const char* option = "--carry-over";
constexpr int patience = 60000;             // ms without any news
constexpr int envelopeMark = 0x56737457;    // VstW

void breathe (juce::AudioPluginInstance& p)
{
    juce::AudioBuffer<float> b (juce::jmax (2, p.getTotalNumInputChannels(), p.getTotalNumOutputChannels()), 512);
    juce::MidiBuffer midi;
    for (int i = 0; i < 4; ++i)
    {
        b.clear();
        midi.clear();
        p.processBlock (b, midi);
        juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
    }
}

juce::MemoryBlock componentOf (juce::AudioPluginInstance& p)
{
    juce::MemoryBlock all, out;
    p.getStateInformation (all);
    if (const auto xml = juce::AudioProcessor::getXmlFromBinary (all.getData(), (int) all.getSize()))
        if (auto* c = xml->getChildByName ("IComponent"))
            out.fromBase64Encoding (c->getAllSubText());
    return out;
}

/** The knobs that the VST2 had as well, if there were so many. A VST3 adds a bypass, the choice of a program and MIDI controllers. */
std::vector<juce::AudioProcessorParameter*> knobsOf (juce::AudioPluginInstance& p, size_t wanted)
{
    static const juce::StringArray added { "current program", "program", "buffer size", "sample rate" };
    std::vector<juce::AudioProcessorParameter*> all, turnable;
    for (auto* k : p.getParameters())
    {
        const auto name = k->getName (64).toLowerCase();
        if (k == p.getBypassParameter() || name.startsWith ("midi cc ") || added.contains (name))
            continue;
        all.push_back (k);
        if (k->isAutomatable())
            turnable.push_back (k);
    }
    if (turnable.size() != wanted && all.size() == wanted)
        return all;
    if (turnable.size() > wanted)
        turnable.resize (wanted);           // what came later stands at the end, or automation in old songs would turn something else
    return turnable;
}

std::vector<float> valuesOf (juce::AudioPluginInstance& p)
{
    std::vector<float> out;
    for (auto* k : p.getParameters())
        if (k->isAutomatable())             // not meters
            out.push_back (k->getValue());
    return out;
}

bool isSame (const std::vector<float>& a, const std::vector<float>& b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (std::abs (a[i] - b[i]) > 1.0e-5f)
            return false;
    return true;
}

juce::MemoryBlock afterItsLength (const juce::MemoryBlock& block)
{
    juce::MemoryOutputStream out;
    out.writeInt ((int) block.getSize());
    out << block;
    return out.getMemoryBlock();
}
}

juce::MemoryBlock CarryOver::envelope (const juce::MemoryBlock& block, int id, const juce::MemoryBlock& example)
{
    // the plugin's own number and version, if it shows them
    int version = 1;
    juce::MemoryInputStream shown (example, false);
    if (example.getSize() >= 40 && shown.readIntBigEndian() == envelopeMark)
    {
        shown.setPosition (32);
        id = shown.readIntBigEndian();
        version = shown.readIntBigEndian();
    }
    juce::MemoryOutputStream out;
    const auto text = [&] (const char* four) { out.write (four, 4); };
    text ("VstW");
    out.writeIntBigEndian (8);
    out.writeIntBigEndian (1);
    out.writeIntBigEndian (0);                                      // not bypassed
    text ("CcnK");
    out.writeIntBigEndian ((int) block.getSize() + 152);            // all that follows, and it is a bank with a block
    text ("FBCh");
    out.writeIntBigEndian (2);
    out.writeIntBigEndian (id);
    out.writeIntBigEndian (version);
    out.writeIntBigEndian (1);
    out.writeIntBigEndian (0);
    out.writeRepeatedByte (0, 124);
    out.writeIntBigEndian ((int) block.getSize());
    out << block;
    return out.getMemoryBlock();
}

bool CarryOver::give (juce::AudioPluginInstance& p, const ImportedProject::Vst2State& old)
{
    breathe (p);
    const auto first = componentOf (p);
    breathe (p);
    const auto values = valuesOf (p);
    const auto own = componentOf (p);
    const bool steady = own == first;           // some write the time into their settings
    const auto took = [&]
    {
        breathe (p);
        return ! isSame (values, valuesOf (p)) || (steady && componentOf (p) != own);
    };

    if (! old.knobs.empty())
    {
        const auto knobs = knobsOf (p, old.knobs.size());
        if (knobs.size() != old.knobs.size())
            return false;
        for (size_t i = 0; i < knobs.size(); ++i)
            knobs[i]->setValue (old.knobs[i]);
        breathe (p);
        return true;
    }
    if (old.block.isEmpty())
        return false;

    enum Form { asItIs, inEnvelope, withLength };
    const auto word = [&] { return own.getSize() >= 4 ? juce::ByteOrder::bigEndianInt (own.getData()) : 0u; };
    std::vector<Form> forms { asItIs, inEnvelope, withLength };
    if (word() == (juce::uint32) envelopeMark)
        forms = { inEnvelope, asItIs };
    else if (own.getSize() > 4 && juce::ByteOrder::swap (word()) == own.getSize() - 4)
        forms = { withLength, asItIs, inEnvelope };

    for (auto form : forms)
    {
        const auto component = form == asItIs ? old.block : form == inEnvelope ? envelope (old.block, old.id, own) : afterItsLength (old.block);
        const auto state = vst3State (component, form == withLength ? component : juce::MemoryBlock());
        p.setStateInformation (state.getData(), (int) state.getSize());
        if (took())
            return true;
    }
    return false;
}

//==============================================================================
CarryOver::CarryOver (std::vector<Order> o, std::function<void (int, int)> progress, std::function<void (std::vector<Order>&)> ready)
    : orders (std::move (o)), self (std::make_shared<CarryOver*> (this)), onProgress (std::move (progress)), onDone (std::move (ready))
{
    std::map<String, std::vector<size_t>> byPlugin;
    for (size_t i = 0; i < orders.size(); ++i)
        byPlugin[orders[i].plugin.createIdentifierString()].push_back (i);
    for (auto& [_, group] : byPlugin)
        groups.push_back (group);
    const auto n = juce::jlimit (1, 3, juce::jmin ((int) groups.size(), juce::SystemStats::getNumCpus() / 2));
    busy = n;
    for (int i = 0; i < n; ++i)
        workers.emplace_back ([this] { work(); });
}

CarryOver::~CarryOver()
{
    stop = true;
    *self = nullptr;
    for (auto& w : workers)
        w.join();
}

void CarryOver::work()
{
    for (int i; ! stop && (i = next++) < (int) groups.size();)
        serve (groups[(size_t) i]);
    if (--busy == 0 && ! stop)
        juce::MessageManager::callAsync ([self = self]
        {
            if (*self == nullptr)
                return;
            auto result = std::move ((*self)->orders);
            const auto tell = (*self)->onDone;          // this object may go away in it
            tell (result);
        });
}

void CarryOver::serve (std::vector<size_t> group)
{
    while (! group.empty() && ! stop)
    {
        const auto folder = File::createTempFile ("torchcarry");
        folder.createDirectory();
        juce::XmlElement xml ("CARRY");
        xml.addChildElement (orders[group[0]].plugin.createXml().release());
        for (auto i : group)
        {
            auto* e = xml.createNewChildElement ("OLD");
            const auto& old = orders[i].old;
            e->setAttribute ("id", old.id);
            e->setAttribute ("block", old.block.toBase64Encoding());
            juce::MemoryOutputStream knobs;
            for (auto k : old.knobs)
                knobs.writeFloat (k);
            e->setAttribute ("knobs", knobs.getMemoryBlock().toBase64Encoding());
        }
        xml.writeTo (folder.getChildFile ("orders.xml"));

        // every answer is a file of its own, so nothing is lost if the plugin crashes on the next one
        size_t answered = 0;
        const auto answer = [&] (size_t n) { return folder.getChildFile (String ((int) n)); };
        const auto tell = [&]
        {
            juce::MessageManager::callAsync ([self = self, n = ++done]
            {
                if (*self != nullptr)
                    (*self)->onProgress (n, (int) (*self)->orders.size());
            });
        };
        const auto collect = [&]
        {
            while (answered < group.size() && answer (answered).existsAsFile())
            {
                auto& o = orders[group[answered]];
                answer (answered).loadFileAsData (o.state);
                if (const auto list = juce::parseXML (folder.getChildFile ("knobs.xml")))
                    for (auto* k : list->getChildIterator())
                        o.knobs.push_back ({ k->getStringAttribute ("id"), k->getStringAttribute ("name") });
                ++answered;
                tell();
            }
        };
        juce::ChildProcess child;
        if (child.start (juce::StringArray { File::getSpecialLocation (File::currentExecutableFile).getFullPathName(), option, folder.getFullPathName() }, 0))
        {
            auto since = juce::Time::getMillisecondCounter();
            bool running = true;
            while (running && ! stop && juce::Time::getMillisecondCounter() - since < (juce::uint32) patience)
            {
                juce::Thread::sleep (20);
                running = child.isRunning();
                const auto before = answered;
                collect();
                if (answered != before)
                    since = juce::Time::getMillisecondCounter();
            }
            if (running)
                child.kill();
        }
        collect();
        folder.deleteRecursively();
        if (answered < group.size())
        {
            ++answered;                             // this one is too much for the plugin
            tell();
        }
        group.erase (group.begin(), group.begin() + (std::ptrdiff_t) answered);
    }
}

bool CarryOver::runHelper (const juce::StringArray& args)
{
    const auto at = args.indexOf (option);
    if (at < 0 || at + 1 >= args.size())
        return false;
    const File folder (args[at + 1]);
    const auto xml = juce::parseXML (folder.getChildFile ("orders.xml"));
    juce::PluginDescription plugin;
    if (xml == nullptr || xml->getFirstChildElement() == nullptr || ! plugin.loadFromXml (*xml->getFirstChildElement()))
        return true;

    int n = 0;
    juce::VST3PluginFormat format;
    for (auto* e : xml->getChildWithTagNameIterator ("OLD"))
    {
        ImportedProject::Vst2State old;
        old.id = e->getIntAttribute ("id");
        old.block.fromBase64Encoding (e->getStringAttribute ("block"));
        juce::MemoryBlock knobs;
        knobs.fromBase64Encoding (e->getStringAttribute ("knobs"));
        juce::MemoryInputStream in (knobs, false);
        while (in.getNumBytesRemaining() >= 4)
            old.knobs.push_back (in.readFloat());

        juce::MemoryBlock state;
        String error;
        if (const auto p = format.createInstanceFromDescription (plugin, 48000, 512, error))
        {
            p->prepareToPlay (48000, 512);
            if (n == 0)
            {
                juce::XmlElement list ("KNOBS");
                for (auto* k : p->getParameters())
                    if (auto* hosted = dynamic_cast<juce::HostedAudioProcessorParameter*> (k))
                    {
                        auto* one = list.createNewChildElement ("KNOB");
                        one->setAttribute ("id", hosted->getParameterID());
                        one->setAttribute ("name", k->getName (128));
                    }
                list.writeTo (folder.getChildFile ("knobs.xml"));
            }
            if (! old.isEmpty() && give (*p, old))
                p->getStateInformation (state);
        }
        const auto temporary = folder.getChildFile ("next");
        if (state.isEmpty())
            temporary.create();                     // an answer as well. Writing nothing would leave no file
        else
            temporary.replaceWithData (state.getData(), state.getSize());
        temporary.moveFileTo (folder.getChildFile (String (n++)));
    }
    return true;
}
} // namespace nd
