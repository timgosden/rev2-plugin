#!/bin/bash
# Double-click to install Rev2 Link for this user.
cd "$(dirname "$0")" || exit 1
mkdir -p ~/Library/Audio/Plug-Ins/Components ~/Library/Audio/Plug-Ins/VST3
rm -rf ~/Library/Audio/Plug-Ins/Components/"Rev2 Link.component" ~/Library/Audio/Plug-Ins/VST3/"Rev2 Link.vst3"
cp -R "Rev2 Link.component" ~/Library/Audio/Plug-Ins/Components/
cp -R "Rev2 Link.vst3" ~/Library/Audio/Plug-Ins/VST3/
xattr -dr com.apple.quarantine ~/Library/Audio/Plug-Ins/Components/"Rev2 Link.component" ~/Library/Audio/Plug-Ins/VST3/"Rev2 Link.vst3" 2>/dev/null
killall -9 AudioComponentRegistrar 2>/dev/null
echo "Installed. Restart Logic and look under AU Instruments > Norcoast Audio > Rev2 Link."
