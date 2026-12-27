#include "Invite.h"
#include <juce_cryptography/juce_cryptography.h>

namespace nd
{
using juce::String;

namespace
{
const String scheme ("torch://");

String checkOf (const String& s)        { return juce::SHA256 (s.toUTF8()).toHexString().substring (0, 4); }

/** The usual home and office networks first, then what is more often a virtual adapter or a VPN. */
int rank (const String& ip)
{
    if (ip.startsWith ("192.168.56."))      return 4;       // VirtualBox
    if (ip.startsWith ("192.168."))         return 0;
    if (ip.startsWith ("10."))              return 1;
    if (ip.startsWith ("100."))             return 2;       // Tailscale
    if (ip.startsWith ("172."))             return 3;
    return 1;
}
}

String thisComputer()
{
    const auto n = juce::SystemStats::getComputerName().replaceCharacters (" @:/#,", "------").trim().substring (0, 40);
    return n.isNotEmpty() ? n : String ("Computer");
}

bool ServerAddress::usesInternet() const
{
    for (auto& h : hosts())
        if (LinkProgram::isId (h))
            return true;
    return false;
}

std::shared_ptr<InternetGuest> ServerAddress::openTunnel() const
{
    const std::lock_guard<std::mutex> l (tunnel->lock);
    if (tunnel->guest == nullptr)
        for (auto& h : hosts())
            if (LinkProgram::isId (h))
            {
                tunnel->guest = std::make_shared<InternetGuest> (h);
                break;
            }
    return tunnel->guest;
}

std::shared_ptr<InternetGuest> ServerAddress::getTunnel() const
{
    const std::lock_guard<std::mutex> l (tunnel->lock);
    return tunnel->guest;
}

std::unique_ptr<FrameSocket> ServerAddress::connect (int index, int timeout, const std::function<bool()>& cancelled) const
{
    const auto h = hosts()[index];
    if (! LinkProgram::isId (h))
        return FrameSocket::connect (h, port, timeout, cancelled);
    const auto t = openTunnel();
    if (! t->waitUntilThrough (longestSearch, cancelled))
        return nullptr;
    return FrameSocket::connect ("127.0.0.1", t->getPort(), 4000, cancelled);
}

juce::StringArray ownAddresses()
{
    std::vector<String> all;
    for (auto& ip : juce::IPAddress::getAllAddresses (false))
        if (const auto t = ip.toString(); t != "0.0.0.0" && ! t.startsWith ("127.") && ! t.startsWith ("169.254."))
            all.push_back (t);
    std::stable_sort (all.begin(), all.end(), [] (auto& a, auto& b) { return rank (a) < rank (b); });
    juce::StringArray out;
    for (auto& a : all)
        if (out.size() < 8)
            out.addIfNotAlreadyThere (a);
    return out;
}

String inviteFor (const ServerAddress& a)
{
    const auto body = a.computer + "@" + a.hosts().joinIntoString (",") + ":" + String (a.port) + "/" + a.password;
    return scheme + body + "#" + checkOf (body);
}

InviteProblem readInvite (const String& pasted, ServerAddress& a)
{
    const auto firstWord = [] (const String& s) { return s.trimStart().initialSectionNotContaining (" \t\r\n\"'<>"); };
    const auto at = pasted.indexOfIgnoreCase (scheme);

    if (at >= 0)
    {
        const auto rest = pasted.substring (at + scheme.length());
        // a mail or a messenger may have broken it into lines
        for (auto body : { firstWord (rest), rest.removeCharacters (" \t\r\n\"'<>") })
        {
            const auto check = body.fromLastOccurrenceOf ("#", false, false).substring (0, 4);
            body = body.upToLastOccurrenceOf ("#", false, false);
            if (body.isEmpty() || checkOf (body) != check.toLowerCase())
                continue;
            const auto where = body.fromFirstOccurrenceOf ("@", false, false).upToFirstOccurrenceOf ("/", false, false);
            auto hosts = juce::StringArray::fromTokens (where.upToLastOccurrenceOf (":", false, false), ",", {});
            hosts.removeEmptyStrings();
            const auto port = where.fromLastOccurrenceOf (":", false, false).getIntValue();
            const auto password = body.fromFirstOccurrenceOf ("/", false, false);
            if (hosts.isEmpty() || port <= 0 || port > 65535 || password.isEmpty())
                return InviteProblem::notAnInvite;
            ServerAddress found { hosts[0], password, port };
            hosts.remove (0);
            found.more = hosts;
            found.computer = body.upToFirstOccurrenceOf ("@", false, false);
            a = found;
            return InviteProblem::none;
        }
        return InviteProblem::cutOff;
    }

    const auto t = pasted.trim().unquoted().trim();
    const auto host = t.upToFirstOccurrenceOf (":", false, false).trim();
    ServerAddress found { host.substring (host.lastIndexOfAnyOf (" \t\r\n\"'<") + 1),
                          firstWord (t.fromFirstOccurrenceOf ("/", false, false)),
                          t.fromFirstOccurrenceOf (":", false, false).upToFirstOccurrenceOf ("/", false, false).getIntValue() };
    const auto end = t.fromLastOccurrenceOf ("#", false, false);
    if (t.containsChar ('#') && t.containsChar ('/') && end.length() == 4 && end.containsOnly ("0123456789abcdef"))
        return InviteProblem::cutOff;           // its beginning is missing
    if (found.host.isEmpty() || found.port <= 0 || found.port > 65535 || ! t.fromFirstOccurrenceOf (":", false, false).containsChar ('/'))
        return InviteProblem::notAnInvite;
    if (found.password.isEmpty())
        return InviteProblem::cutOff;
    a = found;
    return InviteProblem::none;
}
} // namespace nd
