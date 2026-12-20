// SPDX-License-Identifier: BSD-2-Clause-Patent
/*
 * sheng-bt-trackpad: read report 6 from the Xiaomi Bluetooth keyboard/touchpad
 * (VID 3151, PID 1020) and forward each 17-byte report to kern.unixnu_bt_touch.
 * The kernel decodes it into a virtual Apple multitouch trackpad.  The keyboard
 * itself stays with AppleUserHIDEventDriver; this process is only another HID
 * client.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/hid/IOHIDKeys.h>
#include <IOKit/hid/IOHIDManager.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/sysctl.h>

#define BT_TOUCHPAD_REPORT_ID 6u
#define BT_TOUCHPAD_REPORT_LEN 17u

static int g_loggedError;
static int g_loggedReport;

static void send_report(const uint8_t report[BT_TOUCHPAD_REPORT_LEN])
{
    if (sysctlbyname("kern.unixnu_bt_touch", NULL, NULL,
                     (void *)report, BT_TOUCHPAD_REPORT_LEN) == 0)
        return;
    if (!g_loggedError) {
        g_loggedError = 1;
        fprintf(stderr, "sheng-bt-trackpad: kern.unixnu_bt_touch: %s\n", strerror(errno));
    }
}

static void send_zero_report(void)
{
    uint8_t report[BT_TOUCHPAD_REPORT_LEN];
    memset(report, 0, sizeof report);
    report[0] = BT_TOUCHPAD_REPORT_ID;
    send_report(report);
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
    send_report(buffer);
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
