#include "Rev2SlotJob.h"
#include "Rev2Patch.h"
#include "Rev2Params.h"

juce::String Rev2SlotJob::slotName (int bank, int slot)
{
    return "U" + juce::String (bank + 1) + " P" + juce::String (slot + 1).paddedLeft ('0', 3);
}

juce::MemoryBlock Rev2SlotJob::makeProgramDump (int bank, int slot, const juce::MemoryBlock& data)
{
    const juce::uint8 header[] = { Rev2Patch::manufacturerId, Rev2Patch::deviceId, Rev2Patch::programDump,
                                   (juce::uint8) bank, (juce::uint8) slot };
    juce::MemoryBlock out (header, sizeof (header));
    const auto packed = Rev2Patch::pack (static_cast<const juce::uint8*> (data.getData()), Rev2Params::dataSize);
    out.append (packed.getData(), packed.getSize());
    return out;
}

static juce::MemoryBlock unpackDump (const juce::MemoryBlock& dump)
{
    auto data = Rev2Patch::unpack (static_cast<const juce::uint8*> (dump.getData()) + 5, (int) dump.getSize() - 5);
    if ((int) data.getSize() > Rev2Params::dataSize)
        data.setSize ((size_t) Rev2Params::dataSize);
    return data;
}

juce::Result Rev2SlotJob::start (std::vector<Write> list, const juce::File& root, const juce::String& description)
{
    if (isRunning())
        return juce::Result::fail ("Already writing to the Rev2.");
    if (list.empty())
        return juce::Result::fail ("Nothing to send.");
    std::set<int> seen;
    for (auto& w : list)
    {
        if (w.bank < 0 || w.bank > 3 || w.slot < 0 || w.slot > 127)
            return juce::Result::fail ("Only the user banks U1 to U4 can be written.");
        if ((int) w.data.getSize() < Rev2Params::dataSize)
            return juce::Result::fail ("One of the programs isn't a whole Rev2 program.");
        if (! seen.insert (w.bank * 128 + w.slot).second)
            return juce::Result::fail ("The same slot is in the list twice.");
        w.data.setSize ((size_t) Rev2Params::dataSize);
    }
    if (! request || ! send)
        return juce::Result::fail ("The Rev2 isn't connected.");

    writes = std::move (list);
    before.assign (writes.size(), {});
    skip.assign (writes.size(), false);
    backupRoot = root;
    what = description;
    summary = {};
    index = 0;
    retries = 0;
    phase = Phase::backup;
    say ("Backing up the Rev2 first: 0 of " + juce::String ((int) writes.size()));
    askForCurrent();
    return juce::Result::ok();
}

void Rev2SlotJob::stop()
{
    if (isRunning())
        finish (false, phase == Phase::backup ? "Stopped during the backup. Nothing was written to the Rev2."
                                              : "Stopped. " + juce::String (summary.written) + " of " + juce::String ((int) writes.size())
                                                    + " slots had been written; the rest are as they were.");
}

void Rev2SlotJob::say (const juce::String& s)
{
    progressText = s;
    if (onProgress)
        onProgress (s);
}

void Rev2SlotJob::askForCurrent()
{
    // The timer first: a reply may arrive before request() returns.
    startTimer (replyTimeoutMs);
    request (writes[index].bank, writes[index].slot);
}

void Rev2SlotJob::timerCallback()
{
    stopTimer();
    if (phase == Phase::idle)
        return;
    if (phase == Phase::settle)
    {
        phase = Phase::verify;
        retries = 0;
        askForCurrent();
        return;
    }
    // No reply to a request.
    if (++retries <= 2)
    {
        askForCurrent();
        return;
    }
    finish (false, phase == Phase::backup
                       ? "No reply from the Rev2, so there's no backup and nothing was written. On the synth, set GLOBAL > MIDI Sysex Cable to USB."
                       : "The Rev2 stopped answering at " + slotName (writes[index].bank, writes[index].slot) + ". "
                             + juce::String (summary.written) + " slots were written before that.");
}

void Rev2SlotJob::received (const juce::MemoryBlock& dump)
{
    if (phase != Phase::backup && phase != Phase::verify)
        return;
    const auto* d = static_cast<const juce::uint8*> (dump.getData());
    const auto& w = writes[index];
    if (! Rev2Patch::isProgramDump (d, (int) dump.getSize()) || d[3] != w.bank || d[4] != w.slot)
        return;   // not the one asked for; the timeout asks again
    stopTimer();
    retries = 0;

    if (phase == Phase::backup)
    {
        const auto held = unpackDump (dump);
        if ((int) held.getSize() < Rev2Params::dataSize)
        {
            finish (false, "The Rev2 sent a short program for " + slotName (w.bank, w.slot) + ", so nothing was written.");
            return;
        }
        before[index] = dump;
        skip[index] = held == w.data;
        if (++index < writes.size())
        {
            if (index % 16 == 0)
                say ("Backing up the Rev2 first: " + juce::String ((int) index) + " of " + juce::String ((int) writes.size()));
            askForCurrent();
            return;
        }
        backupDone();
        return;
    }

    // Verify: what the slot holds now against what was sent.
    const auto now = unpackDump (dump);
    const auto* a = static_cast<const juce::uint8*> (now.getData());
    const auto* b = static_cast<const juce::uint8*> (w.data.getData());
    int differing = 0;
    bool nameSame = (int) now.getSize() >= Rev2Params::dataSize;
    if (nameSame)
        for (int i = 0; i < Rev2Params::dataSize; ++i)
            if (a[i] != b[i])
            {
                ++differing;
                if (i >= Rev2Params::nameOffset && i < Rev2Params::nameOffset + Rev2Params::nameLength)
                    nameSame = false;
            }
    // The synth may tidy a few bytes of its own. Fewer than 1 in 50 changed, with the name
    // intact, counts as stored and is reported; anything else is tried again.
    if (nameSame && differing <= Rev2Params::dataSize / 50)
    {
        ++summary.written;
        if (differing > 0)
        {
            ++summary.different;
            summary.differentBytes = juce::jmax (summary.differentBytes, differing);
        }
        next();
        return;
    }
    if (++attempts <= 2)
    {
        writeCurrent();
        return;
    }
    finish (false, slotName (w.bank, w.slot) + " didn't read back as sent, so I stopped. "
                       + juce::String (summary.written) + " slots were written before it.");
}

void Rev2SlotJob::backupDone()
{
    // One file per bank, each program as the dump the synth sent, so it goes back where it came from.
    const auto folder = backupRoot.getChildFile (juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H.%M.%S"));
    summary.backup = folder;
    if (! folder.createDirectory())
    {
        finish (false, "Couldn't create the backup folder, so nothing was written.");
        return;
    }
    for (int bank = 0; bank < 4; ++bank)
    {
        juce::MemoryBlock file;
        int count = 0, firstSlot = 0;
        for (size_t i = 0; i < writes.size(); ++i)
            if (writes[i].bank == bank)
            {
                const juce::uint8 f0 = 0xF0, f7 = 0xF7;
                file.append (&f0, 1);
                file.append (before[i].getData(), before[i].getSize());
                file.append (&f7, 1);
                if (count++ == 0)
                    firstSlot = writes[i].slot;
            }
        if (count == 0)
            continue;
        const auto name = "Rev2 U" + juce::String (bank + 1)
                              + (count == 128 ? juce::String() : count == 1 ? " P" + juce::String (firstSlot + 1).paddedLeft ('0', 3)
                                                                            : " (" + juce::String (count) + " slots)") + ".syx";
        const auto target = folder.getChildFile (name);
        juce::MemoryBlock check;
        if (! target.replaceWithData (file.getData(), file.getSize()) || ! target.loadFileAsData (check) || check != file)
        {
            finish (false, "Couldn't write the backup (" + name + "), so nothing was written to the Rev2.");
            return;
        }
    }
    if (readBackup (folder).size() != writes.size())
    {
        finish (false, "The backup didn't read back whole, so nothing was written to the Rev2.");
        return;
    }
    phase = Phase::settle;
    index = writes.size();
    next (true);
}

void Rev2SlotJob::next (bool fromStart)
{
    for (index = fromStart ? 0 : index + 1; index < writes.size() && skip[index]; ++index)
        ++summary.unchanged;
    if (index >= writes.size())
    {
        summary.ok = true;
        finish (true, what + ": " + juce::String (summary.written) + " written"
                          + (summary.unchanged > 0 ? ", " + juce::String (summary.unchanged) + " already the same" : juce::String())
                          + (summary.different > 0 ? ", " + juce::String (summary.different) + " read back slightly changed (up to "
                                                         + juce::String (summary.differentBytes) + " bytes)" : juce::String())
                          + ". Backup: " + summary.backup.getFileName());
        return;
    }
    attempts = 0;
    if (index % 8 == 0 || writes.size() < 8)
        say ("Writing to the Rev2: " + juce::String ((int) index) + " of " + juce::String ((int) writes.size())
                 + " (" + slotName (writes[index].bank, writes[index].slot) + ")");
    writeCurrent();
}

void Rev2SlotJob::writeCurrent()
{
    const auto& w = writes[index];
    phase = Phase::settle;
    startTimer (settleMs * (attempts + 1));   // longer each time it has to try again
    send (makeProgramDump (w.bank, w.slot, w.data));
}

void Rev2SlotJob::finish (bool ok, const juce::String& message)
{
    stopTimer();
    phase = Phase::idle;
    summary.ok = ok;
    summary.message = message;
    progressText = message;
    writes.clear();
    before.clear();
    skip.clear();
    if (onFinished)
        onFinished (summary);
}

std::vector<Rev2SlotJob::Write> Rev2SlotJob::readBackup (const juce::File& folder)
{
    std::vector<Write> out;
    auto files = folder.findChildFiles (juce::File::findFiles, false, "*.syx");
    files.sort();
    for (auto& f : files)
    {
        juce::MemoryBlock mb;
        if (f.getSize() > 16 * 1024 * 1024 || ! f.loadFileAsData (mb))
            continue;
        auto* bytes = static_cast<const juce::uint8*> (mb.getData());
        const int size = (int) mb.getSize();
        for (int i = 0; i < size; ++i)
        {
            if (bytes[i] != 0xF0)
                continue;
            int end = i + 1;
            while (end < size && bytes[end] != 0xF7)
                ++end;
            if (end >= size)
                break;
            auto* d = bytes + i + 1;
            const int n = end - i - 1;
            i = end;
            if (! Rev2Patch::isProgramDump (d, n) || d[3] > 3 || d[4] > 127)
                continue;
            Write w;
            w.bank = d[3];
            w.slot = d[4];
            w.data = Rev2Patch::unpack (d + 5, n - 5);
            if ((int) w.data.getSize() < Rev2Params::dataSize)
                continue;
            w.data.setSize ((size_t) Rev2Params::dataSize);
            out.push_back (std::move (w));
        }
    }
    return out;
}
