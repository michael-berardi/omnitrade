#import <AppKit/AppKit.h>
#import <WebKit/WebKit.h>

#include <functional>
#include <iostream>
#include <string>

namespace pq_app {

void macos_schedule_snapshot(void* wkwebview_ptr,
                             const std::string& out_path,
                             int delay_ms,
                             std::function<void(bool)> on_done) {
    if (!wkwebview_ptr) {
        if (on_done) on_done(false);
        return;
    }
    WKWebView* webview = (__bridge WKWebView*)wkwebview_ptr;
    NSString* nsPath = [NSString stringWithUTF8String:out_path.c_str()];

    dispatch_time_t when = dispatch_time(DISPATCH_TIME_NOW, (int64_t)delay_ms * NSEC_PER_MSEC);
    dispatch_after(when, dispatch_get_main_queue(), ^{
        WKSnapshotConfiguration* cfg = [[WKSnapshotConfiguration alloc] init];
        [webview takeSnapshotWithConfiguration:cfg
                             completionHandler:^(NSImage* image, NSError* error) {
            bool ok = false;
            if (image && !error) {
                NSData* tiff = [image TIFFRepresentation];
                NSBitmapImageRep* rep = [NSBitmapImageRep imageRepWithData:tiff];
                NSData* png = [rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
                if (png) {
                    ok = [png writeToFile:nsPath atomically:YES];
                }
            } else if (error) {
                std::cerr << "WKWebView snapshot error: "
                          << [[error localizedDescription] UTF8String] << "\n";
            }
            if (on_done) on_done(ok);
        }];
    });
}

} // namespace pq_app
