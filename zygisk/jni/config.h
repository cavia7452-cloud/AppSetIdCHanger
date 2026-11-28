#pragma once

#include <string>
#include <unordered_map>

// Holds the resolved device profile for the current process and answers
// per-property spoofing questions. Logic ported from the upstream LSPosed
// module's ConfigManager.java (embedded Pixel 7 Pro defaults + profile.conf overlay).
class Config {
public:
    // Build the config: start from embedded defaults, then overlay the raw
    // contents of the profile.conf file (may be empty).
    void load(const std::string &raw_profile);

    // Decide what a property read should return.
    //   returns true  -> caller must substitute *out* (may be empty = "hidden")
    //   returns false -> caller should pass the real value through
    bool spoof_value(const char *name, std::string &out) const;

    // Convenience accessor for Build.* field spoofing. Returns nullptr if unset.
    const char *get(const char *key) const;

    size_t size() const { return props_.size(); }

private:
    std::unordered_map<std::string, std::string> props_;

    void load_defaults();
    void overlay_profile(const std::string &raw);
    void expand_namespaces();
    void generate_derived();
    void put_if_absent(const char *k, const std::string &v);
};
