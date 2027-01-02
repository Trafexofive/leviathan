#pragma once
// Loaded workflows, by path and by name.
#include <mutex>
#include <string>
#include <vector>

#include "definition.hpp"

namespace leviathan::workflows {

// Reads a manifest. Never throws: what is wrong is in Definition::problems.
// `overlayFrom` finds the file behind `extends: name`.
using FindWorkflow = std::function<std::string(const std::string& name)>;
Definition readWorkflow(const std::string& yaml, const std::string& path, const FindWorkflow& overlayFrom = {});

// References, names and shapes. Runs as part of loading.
void checkWorkflow(Definition& d);

class Library {
   public:
    static Library& instance();

    // From the cache while the file is unchanged on disk.
    DefinitionPtr load(const std::string& path);
    // A path, or the name of a workflow loaded before. Null when there is none.
    DefinitionPtr find(const std::string& nameOrPath);
    // Only by the name of one that was loaded: what an agent may ask for. While
    // its file is broken this is the last good version.
    DefinitionPtr loaded(const std::string& name);
    void setFinder(FindWorkflow f);

   private:
    struct Entry {
        DefinitionPtr def, good;
        long long stamp = 0;
    };
    std::mutex mu_;
    std::map<std::string, Entry> byPath_;
    std::map<std::string, std::string> byName_;
    FindWorkflow finder_;
};


}  // namespace leviathan::workflows
