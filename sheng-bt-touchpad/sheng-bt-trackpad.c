// SPDX-License-Identifier: BSD-2-Clause-Patent
/*
 * sheng-bt-trackpad: read report 6 from the Xiaomi Bluetooth keyboard/touchpad
 * (VID 3151, PID 1020), translate it to Apple MTCompactV7 frames in user space,
 * and feed each frame to kern.unixnu_bt_touch.  The kernel injects the frames
 * into a virtual Apple multitouch trackpad.  The keyboard itself stays with
 * AppleUserHIDEventDriver; this process is only another HID client.
 *
 * The translator lives here rather than in the kernel because the kernel's
 * __PRELINK_TEXT window in the Apple kernelcache is nearly full.
 */
#define _POSIX_C_SOURCE 200809L
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/hid/IOHIDKeys.h>
#include <IOKit/hid/IOHIDManager.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/sysctl.h>
#include <time.h>

#include "bt_touchpad.h"

static int g_loggedError;
static int g_loggedReport;
static struct bt_touchpad_state g_state;

static uint32_t now_ms(void)
{
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
        return 0;
    return (uint32_t)((uint64_t)ts.tv_sec * 1000u +
                      (uint64_t)ts.tv_nsec / 1000000u);
}

static void send_frame(const uint8_t *frame, unsigned length)
{
    if (!frame || !length)
        return;
    if (sysctlbyname("kern.unixnu_bt_touch", NULL, NULL,
                     (void *)frame, length) == 0)
        return;
    if (!g_loggedError) {
        g_loggedError = 1;
        fprintf(stderr, "sheng-bt-trackpad: kern.unixnu_bt_touch: %s\n", strerror(errno));
    }
}

static void process_report(const uint8_t report[BT_TOUCHPAD_REPORT_LEN])
{
    struct bt_touchpad_batch batch;
    const unsigned count = bt_touchpad_report(&g_state, report, now_ms(), &batch);
    for (unsigned i = 0; i < count; ++i)
        send_frame(batch.data[i], batch.length[i]);
}

static void send_zero_report(void)
{
    uint8_t report[BT_TOUCHPAD_REPORT_LEN];
    memset(report, 0, sizeof report);
    report[0] = BT_TOUCHPAD_REPORT_ID;
    process_report(report);
}

static void input_report(void *context, IOReturn result, void *sender,
                         IOHIDReportType type, uint32_t reportID,
                         uint8_t *report, CFIndex reportLength)
{
    (void)context;
    (void)sender;
    if (result != kIOReturnSuccess || type != kIOHIDReportTypeInput || !report)
        return;
    uint8_t buffer[BT_TOUCHPAD_REPORT_LEN];
    if (reportLength == BT_TOUCHPAD_REPORT_LEN && report[0] == BT_TOUCHPAD_REPORT_ID) {
        memcpy(buffer, report, sizeof buffer);
    } else if (reportLength == BT_TOUCHPAD_REPORT_LEN - 1 && reportID == BT_TOUCHPAD_REPORT_ID) {
        buffer[0] = BT_TOUCHPAD_REPORT_ID;
        memcpy(buffer + 1, report, BT_TOUCHPAD_REPORT_LEN - 1);
    } else {
        return;
    }
    if (!g_loggedReport) {
        g_loggedReport = 1;
        fprintf(stderr, "sheng-bt-trackpad: first report (id %u, %u bytes)\n",
                BT_TOUCHPAD_REPORT_ID, BT_TOUCHPAD_REPORT_LEN);
    }
    process_report(buffer);
}

static void device_matched(void *context, IOReturn result, void *sender,
                           IOHIDDeviceRef device)
{
    (void)context;
    (void)sender;
    (void)device;
    if (result == kIOReturnSuccess)
        fprintf(stderr, "sheng-bt-trackpad: keyboard/touchpad connected\n");
}

static void device_removed(void *context, IOReturn result, void *sender,
                           IOHIDDeviceRef device)
{
    (void)context;
    (void)result;
    (void)sender;
    (void)device;
    send_zero_report();
    fprintf(stderr, "sheng-bt-trackpad: keyboard/touchpad removed\n");
}

static CFNumberRef number(int value)
{
    return CFNumberCreate(kCFAllocatorDefault, kCFNumberIntType, &value);
}

int main(void)
{
    IOHIDManagerRef manager = IOHIDManagerCreate(kCFAllocatorDefault, kIOHIDOptionsTypeNone);
    if (!manager) {
        fprintf(stderr, "sheng-bt-trackpad: IOHIDManagerCreate failed\n");
        return 1;
    }
    CFMutableDictionaryRef matching = CFDictionaryCreateMutable(
        kCFAllocatorDefault, 0, &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks);
    if (!matching) {
        fprintf(stderr, "sheng-bt-trackpad: matching dictionary failed\n");
        CFRelease(manager);
        return 1;
    }
    const int vendor = 0x3151;
    const int product = 0x1020;
    CFNumberRef vendorRef = number(vendor);
    CFNumberRef productRef = number(product);
    if (!vendorRef || !productRef) {
        fprintf(stderr, "sheng-bt-trackpad: CFNumberCreate failed\n");
        if (vendorRef) CFRelease(vendorRef);
        if (productRef) CFRelease(productRef);
        CFRelease(matching);
        CFRelease(manager);
        return 1;
    }
    CFDictionarySetValue(matching, CFSTR(kIOHIDVendorIDKey), vendorRef);
    CFDictionarySetValue(matching, CFSTR(kIOHIDProductIDKey), productRef);
    CFRelease(vendorRef);
    CFRelease(productRef);

    IOHIDManagerSetDeviceMatching(manager, matching);
    CFRelease(matching);
    IOHIDManagerRegisterDeviceMatchingCallback(manager, device_matched, NULL);
    IOHIDManagerRegisterDeviceRemovalCallback(manager, device_removed, NULL);
    IOHIDManagerRegisterInputReportCallback(manager, input_report, NULL);
    IOHIDManagerScheduleWithRunLoop(manager, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
    const IOReturn openResult = IOHIDManagerOpen(manager, kIOHIDOptionsTypeNone);
    if (openResult != kIOReturnSuccess)
        fprintf(stderr, "sheng-bt-trackpad: IOHIDManagerOpen 0x%x\n", (unsigned)openResult);
    send_zero_report();
    CFRunLoopRun();
    IOHIDManagerClose(manager, kIOHIDOptionsTypeNone);
    CFRelease(manager);
    return 0;
}
