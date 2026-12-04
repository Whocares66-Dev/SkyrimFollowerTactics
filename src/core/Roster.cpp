#include "core/Roster.h"

#include "core/CoSave.h"

#include <algorithm>
#include <optional>
#include <string_view>

namespace ft
{

bool RosterBook::Contains(const std::string &key) const
{
    return entries_.contains(key);
}

RosterBook::Adoption RosterBook::Consider(const std::string &key, const std::string &name,
                                          const std::vector<std::string> &candidates)
{
    if (entries_.contains(key) || declined_.contains(key))
        return Adoption::No;
    const bool listed = std::ranges::any_of(candidates, [this](const std::string &c) { return pending_.contains(c); });
    if (!listed && !legacy_)
        return Adoption::No;
    aliases_[key].insert(candidates.begin(), candidates.end());
    StrikeAliases(key, {});
    entries_[key] = name;
    return listed ? Adoption::Pending : Adoption::Legacy;
}

void RosterBook::StrikeAliases(const std::string &key, const std::vector<std::string> &also)
{
    pending_.erase(key);
    for (const auto &k : also)
        pending_.erase(k);
    if (const auto it = aliases_.find(key); it != aliases_.end())
        for (const auto &k : it->second)
            pending_.erase(k);
}

bool RosterBook::Add(const std::string &key, const std::string &name, const std::vector<std::string> &alsoKnownAs)
{
    declined_.erase(key);
    aliases_[key].insert(alsoKnownAs.begin(), alsoKnownAs.end());
    StrikeAliases(key, {});
    return entries_.insert_or_assign(key, name).second;
}

bool RosterBook::Remove(const std::string &key, const std::vector<std::string> &alsoKnownAs)
{
    if (legacy_)
        declined_.insert(key);
    StrikeAliases(key, alsoKnownAs);
    return entries_.erase(key) > 0;
}

void RosterBook::Learn(const std::string &key, const std::vector<std::string> &alsoKnownAs)
{
    auto &known = aliases_[key];
    known.insert(alsoKnownAs.begin(), alsoKnownAs.end());
    known.erase(key);
    if (entries_.contains(key))
        StrikeAliases(key, {});
}

bool RosterBook::Saved()
{
    if (!legacy_)
        return false;
    legacy_ = false;
    declined_.clear();
    return true;
}

std::size_t RosterBook::ForgetPending()
{
    const std::size_t dropped = pending_.size();
    pending_.clear();
    return dropped;
}

RosterBook::LoadReport RosterBook::Load(const std::string *roster, const std::string *pending, bool usedBefore,
                                        const std::vector<std::string> &legacyKeys, const std::string &playerKey)
{
    Clear();
    LoadReport report;
    if (!roster)
    {
        legacy_ = usedBefore;
        if (legacy_)
            pending_.insert(legacyKeys.begin(), legacyKeys.end());
    }
    else
    {
        std::string_view in = *roster;
        while (!in.empty())
        {
            const auto key = TakeString(in);
            const auto name = key ? TakeString(in) : std::nullopt;
            if (!key || !name)
            {
                report.cutShort = true;
                break;
            }
            entries_[std::string(*key)] = std::string(*name);
        }
        if (pending)
        {
            std::string_view keys = *pending;
            while (!keys.empty())
            {
                const auto key = TakeString(keys);
                if (!key)
                {
                    report.cutShort = true;
                    break;
                }
                pending_.insert(std::string(*key));
            }
        }
    }
    if (!playerKey.empty())
        pending_.erase(playerKey);
    // One already on the book is not waited for.
    for (const auto &[key, name] : entries_)
        pending_.erase(key);
    report.entries = entries_.size();
    report.pending = pending_.size();
    report.legacy = legacy_;
    return report;
}

void RosterBook::Clear()
{
    entries_.clear();
    pending_.clear();
    declined_.clear();
    aliases_.clear();
    legacy_ = false;
}

std::string RosterBook::Pack() const
{
    std::string out;
    for (const auto &[key, name] : entries_)
    {
        PutString(out, key);
        PutString(out, name);
    }
    return out;
}

std::string RosterBook::PackPending() const
{
    std::string out;
    for (const auto &key : pending_)
        PutString(out, key);
    return out;
}

std::vector<RosterEntry> RosterBook::Entries() const
{
    std::vector<RosterEntry> out;
    out.reserve(entries_.size());
    for (const auto &[key, name] : entries_)
        out.push_back({key, name});
    std::ranges::stable_sort(out, [](const RosterEntry &a, const RosterEntry &b) { return a.name < b.name; });
    return out;
}

const std::string *RosterBook::NameOf(const std::string &key) const
{
    const auto it = entries_.find(key);
    return it == entries_.end() ? nullptr : &it->second;
}

} // namespace ft
