#include "homebrew_apps.hpp"

#include <cassert>
#include <cstdio>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

int main() {
    char root[] = "/tmp/tater-homebrew-XXXXXX";
    assert(mkdtemp(root));
    const std::string base = root;
    assert(mkdir((base + "/nested").c_str(), 0700) == 0);
    std::ofstream(base + "/Zeta.nro").put('z');
    std::ofstream(base + "/nested/alpha.nro").put('a');
    std::ofstream(base + "/nested/ignore.txt").put('x');
    std::ofstream(base + "/._Zeta.nro").put('m');
    assert(symlink(base.c_str(), (base + "/nested/cycle").c_str()) == 0);

    const auto all = tater::scan_homebrew_apps(base);
    assert(all.opened && !all.truncated && all.apps.size() == 2);
    assert(all.apps[0].name == "alpha");
    assert(all.apps[0].path == base + "/nested/alpha.nro");
    assert(all.apps[1].name == "Zeta");

    const auto excluded = tater::scan_homebrew_apps(base, base + "/Zeta.nro");
    assert(excluded.apps.size() == 1 && excluded.apps[0].name == "alpha");
    assert(!tater::scan_homebrew_apps(base + "/missing").opened);

    std::remove((base + "/nested/cycle").c_str());
    std::remove((base + "/nested/alpha.nro").c_str());
    std::remove((base + "/nested/ignore.txt").c_str());
    std::remove((base + "/Zeta.nro").c_str());
    std::remove((base + "/._Zeta.nro").c_str());
    rmdir((base + "/nested").c_str());
    rmdir(base.c_str());
}
