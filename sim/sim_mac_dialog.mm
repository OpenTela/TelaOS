#include "sim_host_path.h"

#import <AppKit/AppKit.h>

namespace Sim {

std::filesystem::path chooseMacFile(bool save) {
    @autoreleasepool {
        NSSavePanel* dialog;
        if (save) {
            dialog = [NSSavePanel savePanel];
            dialog.title = @"Сохранить снимок";
            dialog.allowedFileTypes = @[@"png"];
            dialog.nameFieldStringValue = @"TelaOS.png";
        } else {
            NSOpenPanel* open = [NSOpenPanel openPanel];
            open.title = @"Открыть BAX или HTML";
            open.allowedFileTypes = @[@"bax", @"html", @"htm"];
            dialog = open;
        }
        if ([dialog runModal] != NSModalResponseOK)
            return {};
        const char* path = dialog.URL.fileSystemRepresentation;
        return path ? hostPath(path) : std::filesystem::path{};
    }
}

}  // namespace Sim
