// Manual simulator integration fixture for the production iOS adapter.
// The SDL launch shim below starts a minimal scene-based UIKit host; the real
// notification delegate, queue, replacement, and foreground cancellation run
// unchanged. Provisional authorization avoids a test-only permission dialog.
#import <UIKit/UIKit.h>
#import <UserNotifications/UserNotifications.h>
#define SDL_MAIN_HANDLED
#include <SDL3/SDL_main.h>
#include "notifications/LocalNotifications.h"
#include "downloads/DownloadPlatform.h"
#include "platform/RetiredBmsDownloadsIOS.h"

// Exercise the real launch path without starting background transfers in this
// notification-only host. Both hooks must run before SDL hands off to UIKit.
static bool retiredPrepared, downloadsPrepared;
void retired_bms_downloads::prepareApplicationLaunch() { retiredPrepared = true; }
void downloads::platform::prepareApplicationLaunch() { downloadsPrepared = true; }

static UILabel *statusLabel;
static bool requested = false, scheduled = false;
static void record(NSString *value) {
  NSString *path = [NSHomeDirectory() stringByAppendingPathComponent:@"Documents/status.txt"];
  [value writeToFile:path atomically:YES encoding:NSUTF8StringEncoding error:nullptr];
  statusLabel.text = value;
}

static void replace(NSArray *entries) {
  NSData *json = [NSJSONSerialization dataWithJSONObject:entries options:0 error:nullptr];
  reminders::replacePlan(std::string((const char *)json.bytes, json.length));
}

// The Python runner bounds the whole check. Observe actual center state instead
// of assuming a fixed delay is enough to drain a cold simulator's pending adds.
static void awaitRequests(NSDictionary *expected, dispatch_block_t next) {
  [UNUserNotificationCenter.currentNotificationCenter getPendingNotificationRequestsWithCompletionHandler:
      ^(NSArray<UNNotificationRequest *> *pending) {
        NSMutableDictionary *profiles = [NSMutableDictionary dictionary];
        for (UNNotificationRequest *request in pending)
          profiles[request.identifier] = request.content.userInfo[@"profile"] ?: @"unknown";
        dispatch_async(dispatch_get_main_queue(), ^{
          if ([profiles isEqualToDictionary:expected]) next();
          else dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC / 5),
                              dispatch_get_main_queue(), ^{ awaitRequests(expected, next); });
        });
      }];
}

static void installControl(UNNotificationRequest *item, dispatch_block_t next) {
  [UNUserNotificationCenter.currentNotificationCenter addNotificationRequest:item withCompletionHandler:^(NSError *error) {
    dispatch_async(dispatch_get_main_queue(), ^{
      if (error) record([NSString stringWithFormat:@"FAIL: unrelated request rejected: %@", error]);
      else next();
    });
  }];
}

static void verifyReplacements(NSDictionary *entry) {
  UNMutableNotificationContent *other = [UNMutableNotificationContent new];
  other.title = @"Unrelated";
  other.body = @"This request must survive reminder cleanup.";
  other.userInfo = @{@"profile": @"other"};
  auto trigger = [UNTimeIntervalNotificationTrigger triggerWithTimeInterval:600 repeats:NO];
  auto foreign = [UNNotificationRequest requestWithIdentifier:@"kombo.other" content:other trigger:trigger];
  installControl(foreign, ^{
    NSMutableDictionary *old = [entry mutableCopy];
    old[@"profile"] = @"old";
    record(@"Checking two initial requests");
    replace(@[old, old]);
    awaitRequests(@{@"kombo.0": @"old", @"kombo.1": @"old", @"kombo.other": @"other"}, ^{
      record(@"Checking replacement");
      replace(@[old]);
      replace(@[]);
      replace(@[entry]);
      awaitRequests(@{@"kombo.0": @"smoke-profile", @"kombo.other": @"other"}, ^{
        record(@"Checking foreground cancellation");
        [NSNotificationCenter.defaultCenter postNotificationName:UISceneWillEnterForegroundNotification object:nil];
        awaitRequests(@{@"kombo.other": @"other"}, ^{
          record(@"Scheduling reminders to survive process termination");
          replace(@[old, old]);
          awaitRequests(@{@"kombo.0": @"old", @"kombo.1": @"old", @"kombo.other": @"other"}, ^{
            record(@"READY: latest replacement and foreground cancellation verified");
          });
        });
      });
    });
  });
}

static void requestProvisionalAuthorization() {
  record(@"Requesting provisional authorization in the active scene");
  // Request the same capabilities as the application, delivered quietly by the test host.
  [UNUserNotificationCenter.currentNotificationCenter requestAuthorizationWithOptions:
      UNAuthorizationOptionProvisional | UNAuthorizationOptionAlert | UNAuthorizationOptionSound
      completionHandler:^(BOOL granted, NSError *error) {
        dispatch_async(dispatch_get_main_queue(), ^{
          requested = granted;
          if (!granted) {
            record(@"FAIL: provisional authorization denied");
            return;
          }
          [UNUserNotificationCenter.currentNotificationCenter getNotificationSettingsWithCompletionHandler:^(UNNotificationSettings *settings) {
            dispatch_async(dispatch_get_main_queue(), ^{
              if (!scheduled) record([NSString stringWithFormat:@"Waiting for permission. Authorization=%ld, alerts=%ld, center=%ld",
                                      (long)settings.authorizationStatus, (long)settings.alertSetting,
                                      (long)settings.notificationCenterSetting]);
            });
          }];
        });
      }];
}

@interface SmokeScene : NSObject <UIWindowSceneDelegate>
@property(nonatomic, strong) UIWindow *window;
@end
@implementation SmokeScene
- (void)scene:(UIScene *)scene willConnectToSession:(UISceneSession *)session options:(UISceneConnectionOptions *)options {
  self.window = [[UIWindow alloc] initWithWindowScene:(UIWindowScene *)scene];
  UIViewController *view = [UIViewController new];
  view.view.backgroundColor = UIColor.systemBackgroundColor;
  statusLabel = [[UILabel alloc] initWithFrame:CGRectMake(20, 180, 340, 220)];
  statusLabel.numberOfLines = 0;
  statusLabel.textColor = UIColor.labelColor;
  [view.view addSubview:statusLabel];
  self.window.rootViewController = view;
  [self.window makeKeyAndVisible];
  record([NSString stringWithFormat:@"Started. Delegate=%@. Scene cold response=%@",
      NSStringFromClass(UNUserNotificationCenter.currentNotificationCenter.delegate.class), options.notificationResponse ? @"yes" : @"no"]);
}

- (void)sceneDidBecomeActive:(UIScene *)scene {
  static bool started = false;
  if (started) return;
  started = true;
  if ([NSProcessInfo.processInfo.arguments containsObject:@"--await-center"]) {
    record(@"Waiting for the simulator notification service");
    [UNUserNotificationCenter.currentNotificationCenter getNotificationSettingsWithCompletionHandler:^(UNNotificationSettings *settings) {
      dispatch_async(dispatch_get_main_queue(), ^{
        record(settings ? @"READY: notification service responded" : @"FAIL: settings unavailable");
      });
    }];
    return;
  }
  if ([NSProcessInfo.processInfo.arguments containsObject:@"--verify-existing"]) {
    record(@"Checking startup cancellation");
    awaitRequests(@{@"kombo.other": @"other"}, ^{
      record(@"PASS: startup cancels only owned requests");
    });
    return;
  }
  // The app reads settings before enabling reminders. Wait for that same
  // callback on a fresh simulator before asking for provisional access.
  record(@"Reading initial notification settings");
  reminders::refreshPermission();
  __block bool asking = false;
  [NSTimer scheduledTimerWithTimeInterval:0.2 repeats:YES block:^(NSTimer *timer) {
    if (!asking) {
      if (reminders::permission() == reminders::Permission::Unknown) return;
      if (reminders::permission() == reminders::Permission::Denied) {
        record(@"FAIL: permission was denied before the test");
        [timer invalidate];
        return;
      }
      asking = true;
      requestProvisionalAuthorization();
      return;
    }
    if (requested && !scheduled) reminders::refreshPermission();
    const auto tap = reminders::takeTapProfile();
    if (!tap.empty()) record([@"TAP RECEIVED: " stringByAppendingString:[NSString stringWithUTF8String:tap.c_str()]]);
    if (requested && !scheduled && reminders::permission() == reminders::Permission::Granted) {
      [timer invalidate];
      scheduled = true;
      record(@"Checking pending requests");
      NSCalendar *calendar = [[NSCalendar alloc] initWithCalendarIdentifier:NSCalendarIdentifierGregorian];
      NSDateComponents *date = [calendar components:NSCalendarUnitYear|NSCalendarUnitMonth|NSCalendarUnitDay|NSCalendarUnitHour|NSCalendarUnitMinute
          fromDate:[NSDate dateWithTimeIntervalSinceNow:300]];
      NSDictionary *entry = @{@"year":@(date.year), @"month":@(date.month), @"day":@(date.day), @"hour":@(date.hour), @"minute":@(date.minute),
          @"title":@"Combo smoke", @"body":@"Tap to test a cold notification launch.", @"profile":@"smoke-profile"};
      verifyReplacements(entry);
    }
  }];
}
@end
@interface SmokeDelegate : NSObject <UIApplicationDelegate>
@end
@implementation SmokeDelegate
- (BOOL)application:(UIApplication *)application didFinishLaunchingWithOptions:(NSDictionary *)options { return YES; }
- (UISceneConfiguration *)application:(UIApplication *)application configurationForConnectingSceneSession:(UISceneSession *)session options:(UISceneConnectionOptions *)options {
  UISceneConfiguration *config = [[UISceneConfiguration alloc] initWithName:@"Smoke" sessionRole:session.role];
  config.delegateClass = SmokeScene.class;
  return config;
}
@end
int AsoBMaShowMain(int, char **) { return 0; }
extern "C" int SDL_RunApp(int argc, char **argv, SDL_main_func, void *) {
  if (!retiredPrepared || !downloadsPrepared || !UNUserNotificationCenter.currentNotificationCenter.delegate) {
    record(@"FAIL: missing application launch setup");
    return 1;
  }
  return UIApplicationMain(argc, argv, nil, @"SmokeDelegate");
}
