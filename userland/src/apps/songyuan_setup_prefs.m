/* Explicit first-run preference merge for the songyuan development port.
 * Rules: UniXNU skip-setup guide at bd127c008cdc584b83cf00eaea269e4f1adf3cc8.
 * This does not create activation records, change management policy, disable
 * watchdogs or change device identity. Unknown preference keys are retained.
 */
#import <Foundation/Foundation.h>
#include <sys/stat.h>
#include <sys/mount.h>
#include <fcntl.h>
#include <errno.h>
#include <unistd.h>

static NSDictionary *merged(NSDictionary *base, NSDictionary *updates) {
    NSMutableDictionary *out=[base mutableCopy];
    for(NSString *key in updates) {
        id old=out[key],value=updates[key];
        out[key]=[old isKindOfClass:NSDictionary.class] && [value isKindOfClass:NSDictionary.class] ? merged(old,value) : value;
    }
    return out;
}
static BOOL syncPath(NSString *path, BOOL directory) {
    int fd=open(path.fileSystemRepresentation,O_RDONLY|(directory?O_DIRECTORY:0));
    if(fd<0)return NO;int result=fsync(fd);close(fd);return result==0;
}
int main(int argc,char **argv) { @autoreleasepool {
    BOOL apply=argc==2 && !strcmp(argv[1],"--apply");
    if(argc!=2 || (!apply && strcmp(argv[1],"--check"))) {
        fprintf(stderr,"usage: songyuan-setup-prefs --check | --apply\n");return 2;
    }
    NSDictionary *version=[NSDictionary dictionaryWithContentsOfFile:@"/System/Library/CoreServices/SystemVersion.plist"];
    NSString *build=version[@"ProductBuildVersion"];
    if(![build isEqualToString:@"23G90"]) {fprintf(stderr,"unsupported or unreadable system build\n");return 1;}
    struct statfs fs;
    if(statfs("/private/var",&fs) || strcmp(fs.f_fstypename,"apfs")) {fprintf(stderr,"requires existing APFS Data\n");return 1;}
    NSDictionary *rules=@{
        @"com.apple.purplebuddy":@{@"SetupDone":@YES,@"SetupFinishedAllSteps":@YES,@"SetupVersion":@11,@"daemonizeNeedsToRun":@NO},
        @"com.apple.purplebuddy.notbackedup":@{@"ShouldRunDiagnosticsMiniBuddy":@NO,@"ShouldRunHSA2MiniBuddy":@NO,@"ShouldRunKeychainSyncMiniBuddy":@NO,@"ShouldRunMesaMiniBuddy":@NO,@"ShouldRunPaymentMiniBuddy":@NO,@"ShouldRunStandardMiniBuddy":@NO,@"SilentICDPUpgrade":@NO},
        @"com.apple.migration":@{@"LastSystemVersion":build,@"DMUserDataDisposition":@{@"SyntheticDidUpgrade":@NO,@"buildVersion":build}}
    };
    NSString *prefs=@"/private/var/mobile/Library/Preferences";
    NSString *backup=[NSString stringWithFormat:@"/private/var/db/songyuan-setup-pref-backup/%llu-%d",(unsigned long long)(NSDate.date.timeIntervalSince1970*1000),getpid()];
    NSMutableDictionary *outputs=[NSMutableDictionary dictionary];
    NSFileManager *fm=NSFileManager.defaultManager;NSError *error=nil;
    /* Validate all original files before making any change. */
    for(NSString *name in rules) {
        NSString *path=[prefs stringByAppendingPathComponent:[name stringByAppendingString:@".plist"]];
        struct stat st;BOOL exists=lstat(path.fileSystemRepresentation,&st)==0;
        if(!exists && errno!=ENOENT) {fprintf(stderr,"cannot inspect preference file\n");return 1;}
        if(exists && (!S_ISREG(st.st_mode) || st.st_size>1024*1024)) {fprintf(stderr,"invalid preference file\n");return 1;}
        NSData *bytes=exists?[NSData dataWithContentsOfFile:path options:0 error:&error]:nil;
        id old=exists && bytes?[NSPropertyListSerialization propertyListWithData:bytes options:0 format:NULL error:&error]:@{};
        if(![old isKindOfClass:NSDictionary.class] || (exists && !bytes)) {fprintf(stderr,"unreadable preference dictionary\n");return 1;}
        NSData *updated=[NSPropertyListSerialization dataWithPropertyList:merged(old,rules[name]) format:NSPropertyListBinaryFormat_v1_0 options:0 error:&error];
        if(!updated) {fprintf(stderr,"cannot serialize preferences\n");return 1;}
        outputs[path]=updated;
    }
    if(!apply) {printf("CHECK PASS build=%s files=%lu; no changes\n",build.UTF8String,(unsigned long)outputs.count);return 0;}
    if(geteuid()!=0) {fprintf(stderr,"--apply requires root\n");return 1;}
    if(![fm createDirectoryAtPath:backup withIntermediateDirectories:YES attributes:@{NSFilePosixPermissions:@0700} error:&error])return 1;
    for(NSString *path in outputs) if([fm fileExistsAtPath:path]) {
        NSString *copy=[backup stringByAppendingPathComponent:path.lastPathComponent];
        if(![fm copyItemAtPath:path toPath:copy error:&error] || chmod(copy.fileSystemRepresentation,0600) || !syncPath(copy,NO))return 1;
    }
    if(!syncPath(backup,YES))return 1;
    for(NSString *path in outputs) {
        if(![(NSData *)outputs[path] writeToFile:path options:NSDataWritingAtomic error:&error] ||
           chown(path.fileSystemRepresentation,501,501) || chmod(path.fileSystemRepresentation,0600) || !syncPath(path,NO)) {
            fprintf(stderr,"preference merge failed; originals retained at %s\n",backup.UTF8String);return 1;
        }
    }
    if(!syncPath(prefs,YES))return 1;
    printf("APPLY PASS build=%s backup=%s; restart the user session to reload preferences\n",build.UTF8String,backup.UTF8String);return 0;
}}
