// SPDX-License-Identifier: Apache-2.0
// Apple data directory for the `Files` host API (host/files.h): Application
// Support/<app name> on macOS, the app container's Application Support on iOS.
#if defined(__APPLE__)

#import <Foundation/Foundation.h>

#include "host/files.h"

namespace gea::host::files_platform {

std::string dataDirectory() {
  NSURL *base = [NSFileManager.defaultManager URLsForDirectory:NSApplicationSupportDirectory
                                                     inDomains:NSUserDomainMask]
                    .firstObject;
  if (!base) return std::string();
  NSBundle *bundle = NSBundle.mainBundle;
  NSString *name = [bundle objectForInfoDictionaryKey:@"CFBundleName"] ?: bundle.bundleIdentifier
                                                                       ?: NSProcessInfo.processInfo.processName;
  return std::string([base.path stringByAppendingPathComponent:name].UTF8String ?: "");
}

}  // namespace gea::host::files_platform

#endif
