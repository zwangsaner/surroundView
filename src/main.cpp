#include <exception>
#include <iostream>

#include "mdc_stitch/config.hpp"
#include "mdc_stitch/roundview_stitcher.hpp"

int main(int argc, char** argv)
{
    if (argc != 2) {
        std::cerr << "usage: roundview_stitch <config.toml>\n";
        return 2;
    }

    try {
        const mdc_stitch::RoundviewConfig config = mdc_stitch::RoundviewConfig::loadFromToml(argv[1]);
        mdc_stitch::runFileOnce(config);
        std::cout << "roundview stitching finished: " << config.file_io.output_path << '\n';
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "roundview stitching failed: " << e.what() << '\n';
        return 1;
    }
}
