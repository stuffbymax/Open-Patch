// Parses a repository.json with the client's parser and prints what the console app would see.
#include <cstdio>
#include "../src/core/util.h"
#include "../src/repositories/repository.h"
using namespace op;
int main(int argc, char** argv) {
    if (argc < 2) { puts("usage: parse_repo FILE"); return 2; }
    std::string text, err; Repository r;
    if (!ReadFile(argv[1], &text, kMaxRepositoryBytes + 1)) { puts("cannot read file"); return 2; }
    if (!ParseRepository(text, &r, &err)) { printf("REJECTED: %s\n", err.c_str()); return 1; }
    int p = 0; for (auto& g : r.games) p += (int)g.patches.size();
    printf("name=\"%s\" games=%zu patches=%d skipped=%d interval=%d\n", r.meta.name.c_str(), r.games.size(), p, r.skippedEntries, r.meta.updateIntervalSec);
    for (auto& w : r.warnings) printf("  warning: %s\n", w.c_str());
    for (auto& g : r.games) for (auto& pt : g.patches) printf("  %s %s v%s %s sha=%s base=%s mirrors=%zu\n", g.titleId.c_str(), g.title.c_str(), pt.version.c_str(), FormatBytes(pt.size).c_str(), pt.sha256.empty() ? "-" : "yes", pt.requiredBaseVersion.c_str(), pt.mirrors.size());
    return 0;
}
