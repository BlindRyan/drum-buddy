// SPDX-License-Identifier: GPL-3.0-or-later

#include "Grooves.h"

namespace drumbuddy {

const juce::StringArray& GrooveLibrary::preferredOrder() {
    static const juce::StringArray order { "rock", "pop", "country", "swing", "blues" };
    return order;
}

static Groove readGroove(const juce::var& g) {
    Groove out;
    out.id = g["id"].toString();
    out.drummer = g["drummer"].toString();
    out.sub = g["sub"].toString();
    out.bpm = (int) g["bpm"];
    out.busy = g.hasProperty("busy") ? (int) g["busy"] : 1;
    if (auto* bars = g["bars"].getArray())
        for (const auto& b : *bars) {
            Bar bar;
            if (auto* hits = b.getArray())
                for (const auto& h : *hits) {
                    auto* a = h.getArray();
                    if (a == nullptr || a->size() < 3) continue;
                    bool ok = false;
                    const Piece p = pieceFromName((*a)[1].toString(), ok);
                    if (!ok) continue;
                    bar.hits.push_back({ (double) (*a)[0], p, (int) (*a)[2] });
                }
            std::sort(bar.hits.begin(), bar.hits.end(), [](const Hit& x, const Hit& y) { return x.beat < y.beat; });
            out.bars.push_back(std::move(bar));
        }
    return out;
}

bool GrooveLibrary::load(const juce::File& file, juce::String& error) {
    const auto json = juce::JSON::parse(file);
    auto* styles = json["styles"].getDynamicObject();
    if (styles == nullptr) { error = "The grooves are missing (grooves.json)"; return false; }
    mCredit = json["credit"].toString();
    std::vector<Style> all;
    for (const auto& prop : styles->getProperties()) {
        Style s;
        s.key = prop.name.toString();
        s.name = prop.value["name"].toString();
        s.swing = (bool) prop.value["swing"];
        s.beatsPerBar = prop.value.hasProperty("beatsPerBar") ? (int) prop.value["beatsPerBar"] : 4;
        if (auto* gs = prop.value["grooves"].getArray())
            for (const auto& g : *gs) { auto gr = readGroove(g); if (!gr.bars.empty()) s.grooves.push_back(std::move(gr)); }
        if (auto* fs = prop.value["fills"].getArray())
            for (const auto& f : *fs) { auto fr = readGroove(f); if (!fr.bars.empty()) s.fills.push_back(std::move(fr)); }
        if (!s.grooves.empty()) all.push_back(std::move(s));
    }
    if (all.empty()) { error = "No grooves found"; return false; }
    mStyles.clear();
    for (const auto& key : preferredOrder())
        for (auto& s : all) if (s.key == key) mStyles.push_back(s);
    for (auto& s : all)
        if (!preferredOrder().contains(s.key)) mStyles.push_back(s);
    return true;
}

int GrooveLibrary::indexOf(const juce::String& key) const {
    for (size_t i = 0; i < mStyles.size(); ++i)
        if (mStyles[i].key == key) return (int) i;
    return -1;
}

} // namespace drumbuddy
