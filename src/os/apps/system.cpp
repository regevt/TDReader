// System: battery, memory and uptime.
#include <esp_system.h>

#include "apps.h"
#include "hw/hw.h"
#include "os/display_port.h"
#include "os/power.h"

namespace os::apps {

namespace {

lv_obj_t *awakeUse, *asleepUse;
lv_obj_t *battery, *voltage, *current, *capacity, *temp, *charger, *usb, *uptime, *heap, *psram;
lv_timer_t *timer = nullptr;

void refresh(lv_timer_t *) {
    // The app screen may be gone: the timer is deleted with it (see below).
    char buf[32];
    const hw::BatteryInfo b = hw::batteryInfo();
    if (!b.gaugeOk) {
        lv_label_set_text(battery, "unknown");
    } else {
        lv_label_set_text_fmt(battery, "%d%%", b.percent);
        lv_label_set_text_fmt(voltage, "%u.%02u V", b.millivolts / 1000, b.millivolts % 1000 / 10);
        lv_label_set_text_fmt(current, "%+d mA", b.milliamps);
        lv_label_set_text_fmt(capacity, "%u / %u mAh", b.remainingMah, b.fullMah);
        snprintf(buf, sizeof buf, "%.1f C", b.tempC);
        lv_label_set_text(temp, buf);
    }
    const power::Usage u = power::usage();
    auto use = [&](lv_obj_t *label, float ma, uint32_t minutes) {
        if (ma < 0) {
            lv_label_set_text(label, "measuring...");
            return;
        }
        snprintf(buf, sizeof buf, "%.1f mA (%luh %02lum)", ma, (unsigned long)(minutes / 60),
                 (unsigned long)(minutes % 60));
        lv_label_set_text(label, buf);
    };
    use(awakeUse, u.awakeMa, u.awakeMinutes);
    use(asleepUse, u.asleepMa, u.asleepMinutes);
    lv_label_set_text(charger, b.charger);
    lv_label_set_text(usb, b.usb ? "connected" : "no");
    const uint32_t s = millis() / 1000;
    snprintf(buf, sizeof buf, "%luh %02lum", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60));
    lv_label_set_text(uptime, buf);
    lv_label_set_text_fmt(heap, "%lu/%lu KB", (unsigned long)(ESP.getFreeHeap() / 1024),
                          (unsigned long)(ESP.getHeapSize() / 1024));
    lv_label_set_text_fmt(psram, "%lu/%lu KB", (unsigned long)(ESP.getFreePsram() / 1024),
                          (unsigned long)(ESP.getPsramSize() / 1024));
}

void onDeleted(lv_event_t *) {
    if (timer) lv_timer_del(timer);
    timer = nullptr;
}


}  // namespace

void buildSystem(lv_obj_t *content) {
    ui::section(content, "Battery");
    battery = ui::infoRow(content, "Level", "");
    voltage = ui::infoRow(content, "Voltage", "");
    current = ui::infoRow(content, "Current", "");
    capacity = ui::infoRow(content, "Capacity", "");
    temp = ui::infoRow(content, "Temperature", "");
    charger = ui::infoRow(content, "Charger", "");
    usb = ui::infoRow(content, "USB power", "");
    ui::section(content, "Average use (on battery)");
    awakeUse = ui::infoRow(content, "Awake", "");
    asleepUse = ui::infoRow(content, "Asleep", "");
    ui::section(content, "System");
    uptime = ui::infoRow(content, "Uptime", "");
    heap = ui::infoRow(content, "Free RAM", "");
    psram = ui::infoRow(content, "Free PSRAM", "");
    ui::infoRow(content, "Built", __DATE__);
    refresh(nullptr);
    timer = lv_timer_create(refresh, 5000, nullptr);
    lv_obj_add_event_cb(content, onDeleted, LV_EVENT_DELETE, nullptr);
}

}  // namespace os::apps
