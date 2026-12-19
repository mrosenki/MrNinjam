#include "mrninjam/ui/native_folder_picker.h"

#import <AppKit/AppKit.h>

namespace mrninjam::ui {

std::string BrowseForRecordingFolder(const std::string& current_path) {
  return BrowseForFolder(
      current_path, "Choose a folder for NINJAM session recordings.", true);
}

std::string BrowseForFolder(const std::string& current_path,
                            const std::string& prompt,
                            const bool allow_create) {
  @autoreleasepool {
    NSOpenPanel* panel = [NSOpenPanel openPanel];
    panel.canChooseDirectories = YES;
    panel.canChooseFiles = NO;
    panel.allowsMultipleSelection = NO;
    panel.canCreateDirectories = allow_create ? YES : NO;
    panel.prompt = @"Choose";
    NSString* message = [NSString stringWithUTF8String:prompt.c_str()];
    panel.message = message == nil ? @"" : message;
    if (!current_path.empty()) {
      NSString* path = [NSString stringWithUTF8String:current_path.c_str()];
      // A new instance may not have created its recordings directory yet.
      if (path.isAbsolutePath) {
        BOOL directory = NO;
        while (path.length > 1) {
          if ([[NSFileManager defaultManager] fileExistsAtPath:path isDirectory:&directory] && directory) {
            panel.directoryURL = [NSURL fileURLWithPath:path isDirectory:YES];
            break;
          }
          path = path.stringByDeletingLastPathComponent;
        }
      }
    }
    if ([panel runModal] != NSModalResponseOK || panel.URL == nil)
      return {};
    const char* utf8 = panel.URL.path.UTF8String;
    return utf8 == nullptr ? std::string{} : std::string(utf8);
  }
}

void RevealInFileBrowser(const std::string& path) {
  @autoreleasepool {
    NSString* value = [NSString stringWithUTF8String:path.c_str()];
    if (value == nil)
      return;
    NSURL* url = [NSURL fileURLWithPath:value];
    BOOL directory = NO;
    if (![[NSFileManager defaultManager] fileExistsAtPath:value isDirectory:&directory]) return;
    // Let the host finish dispatching the click before Finder takes focus.
    // Only retain Foundation objects, never a plugin view or its callbacks.
    NSWorkspace* workspace = [NSWorkspace sharedWorkspace];
    if (directory)
      [workspace performSelectorOnMainThread:@selector(openURL:) withObject:url waitUntilDone:NO];
    else
      [workspace performSelectorOnMainThread:@selector(activateFileViewerSelectingURLs:)
                                 withObject:@[url] waitUntilDone:NO];
  }
}

}  // namespace mrninjam::ui
