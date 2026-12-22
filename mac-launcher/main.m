// Soul Eater Mac icon launcher: finds the game folder next to the app and becomes the game.
// A real Mac program instead of a shell script. Log: ~/Library/Logs/SoulEater-launcher.log
#import <Cocoa/Cocoa.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <ftw.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/xattr.h>
#include <unistd.h>

extern char **environ;

static void Say(NSString *format, ...) {
    va_list args;
    va_start(args, format);
    NSString *text = [[NSString alloc] initWithFormat:format arguments:args];
    va_end(args);
    fprintf(stderr, "%s\n", text.UTF8String);
    fflush(stderr);
}

static void PrepareWindows(void) {
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
    [NSApp activateIgnoringOtherApps:YES];
}

static int Fail(NSString *text) {
    Say(@"FAILED: %@", text);
    PrepareWindows();
    NSAlert *alert = [NSAlert new];
    alert.messageText = @"Soul Eater could not start";
    alert.informativeText = text;
    [alert runModal];
    return 1;
}

// macOS runs a downloaded app from a hidden read-only copy. Ask macOS for the real place.
static NSURL *RealAppURL(void) {
    NSURL *url = NSBundle.mainBundle.bundleURL;
    void *security = dlopen("/System/Library/Frameworks/Security.framework/Security", RTLD_LAZY);
    if (!security) return url;
    Boolean (*isMoved)(CFURLRef, bool *, CFErrorRef *) = dlsym(security, "SecTranslocateIsTranslocatedURL");
    CFURLRef (*original)(CFURLRef, CFErrorRef *) = dlsym(security, "SecTranslocateCreateOriginalPathForURL");
    bool moved = false;
    if (isMoved && original && isMoved((__bridge CFURLRef)url, &moved, NULL) && moved) {
        CFURLRef real = original((__bridge CFURLRef)url, NULL);
        Say(@"started from a hidden copy, real app: %@", ((__bridge NSURL *)real).path);
        if (real) return CFBridgingRelease(real);
    }
    return url;
}

// 0 = game folder, otherwise the reason (EPERM/EACCES = macOS refused access)
static int CheckFolder(NSString *folder) {
    if (!folder.length) return ENOENT;
    for (NSString *name in @[@"init.lua", @"SoulEater"]) {
        int fd = open([folder stringByAppendingPathComponent:name].fileSystemRepresentation, O_RDONLY);
        if (fd < 0) {
            int reason = errno;
            Say(@"cannot open %@ in %@: %s", name, folder, strerror(reason));
            return reason;
        }
        close(fd);
    }
    return 0;
}

static int ClearQuarantine(const char *path, const struct stat *info, int type, struct FTW *place) {
    removexattr(path, "com.apple.quarantine", XATTR_NOFOLLOW);
    return 0;
}

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        NSString *logs = [NSHomeDirectory() stringByAppendingPathComponent:@"Library/Logs"];
        [NSFileManager.defaultManager createDirectoryAtPath:logs withIntermediateDirectories:YES attributes:nil error:nil];
        int log = open([logs stringByAppendingPathComponent:@"SoulEater-launcher.log"].fileSystemRepresentation, O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (log >= 0) { dup2(log, 1); dup2(log, 2); if (log > 2) close(log); }

        Say(@"Soul Eater launcher %@, macOS %@", NSBundle.mainBundle.infoDictionary[@"CFBundleShortVersionString"], NSProcessInfo.processInfo.operatingSystemVersionString);
        Say(@"started from: %@", NSBundle.mainBundle.bundlePath);

        NSUserDefaults *saved = NSUserDefaults.standardUserDefaults;
        NSString *folder = RealAppURL().URLByDeletingLastPathComponent.path;
        int reason = CheckFolder(folder);
        if (reason == EPERM || reason == EACCES)
            return Fail(@"macOS did not allow Soul Eater to read its game folder.\n\nOpen System Settings > Privacy & Security > Files and Folders and allow Soul Eater, or move the whole game folder to your home folder.");
        if (reason) {
            // the app was moved out of the game folder: use the folder chosen before, or ask once
            folder = [saved stringForKey:@"GameFolder"];
            if (CheckFolder(folder)) {
                PrepareWindows();
                NSOpenPanel *panel = [NSOpenPanel openPanel];
                panel.canChooseFiles = NO;
                panel.canChooseDirectories = YES;
                panel.message = @"The game files are not next to the Soul Eater app. Choose the Soul Eater game folder.";
                panel.prompt = @"Play";
                if ([panel runModal] != NSModalResponseOK) return 0;
                folder = panel.URL.path;
                if (CheckFolder(folder))
                    return Fail(@"That folder does not hold the Soul Eater game files. Choose the folder with the file named SoulEater, or download the game again.");
                [saved setObject:folder forKey:@"GameFolder"];
                [saved synchronize];
            }
        }
        Say(@"game folder: %@", folder);

        if (chdir(folder.fileSystemRepresentation))
            return Fail([NSString stringWithFormat:@"The game folder could not be opened (%s).", strerror(errno)]);
        nftw(".", ClearQuarantine, 32, FTW_PHYS);

        NSString *game = [folder stringByAppendingPathComponent:@"SoulEater"];
        const char *path = game.fileSystemRepresentation;
        chmod(path, 0755);
        if (getxattr(path, "com.apple.quarantine", NULL, 0, 0, XATTR_NOFOLLOW) >= 0) Say(@"warning: the download mark is still on the game file");

        // become the game; on Apple Silicon always the native one, never Rosetta
        posix_spawnattr_t how;
        posix_spawnattr_init(&how);
        posix_spawnattr_setflags(&how, POSIX_SPAWN_SETEXEC);
        int arm = 0;
        size_t size = sizeof(arm), count = 0;
        if (!sysctlbyname("hw.optional.arm64", &arm, &size, NULL, 0) && arm) {
            cpu_type_t cpu = CPU_TYPE_ARM64;
            posix_spawnattr_setbinpref_np(&how, 1, &cpu, &count);
        }
        char *args[] = {(char *)path, NULL};
        Say(@"starting the game");
        int error = posix_spawn(NULL, path, NULL, &how, args, environ);
        return Fail([NSString stringWithFormat:@"macOS did not start the game file (%s).", strerror(error)]);
    }
}
