// Settings: one switch per feature (see os/features.h), and the Wi-Fi
// network picker (tap the Wi-Fi row while Wi-Fi is on).
#include "apps.h"
#include "os/display_port.h"
#include "os/features.h"
#include "os/input_port.h"
#include "os/net.h"
#include "os/webfiles.h"
#include "os/power.h"

namespace os::apps {

namespace {

lv_obj_t *calibrateButton = nullptr;  // shown only while touch is on
lv_obj_t *chooseButton = nullptr;     // "Choose network", only while Wi-Fi is on
void setShown(lv_obj_t *o, bool on);

void onSwitch(lv_event_t *e) {
    lv_obj_t *sw = lv_event_get_target(e);
    const auto f = (features::Feature)(uintptr_t)lv_event_get_user_data(e);
    features::set(f, lv_obj_has_state(sw, LV_STATE_CHECKED));
    if (f == features::Touch) setShown(calibrateButton, features::enabled(f));
    if (f == features::Wifi) setShown(chooseButton, features::enabled(f));
}

// Keys select a whole row (framed), not its switch; Enter flips the switch.
void onRowKey(lv_event_t *e) {
    lv_indev_t *indev = lv_indev_get_act();
    if (!indev || lv_indev_get_type(indev) != LV_INDEV_TYPE_KEYPAD) return;  // touch: the switch itself
    lv_obj_t *sw = (lv_obj_t *)lv_event_get_user_data(e);
    if (lv_obj_has_state(sw, LV_STATE_CHECKED)) lv_obj_clear_state(sw, LV_STATE_CHECKED);
    else lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_event_send(sw, LV_EVENT_VALUE_CHANGED, nullptr);
}

void keyRow(lv_obj_t *row, lv_obj_t *sw) {
    lv_group_remove_obj(sw);
    lv_group_add_obj(lv_group_get_default(), row);  // this screen's group (it may not be showing yet)
    for (lv_style_selector_t st : {LV_STATE_FOCUSED, LV_STATE_FOCUS_KEY}) {  // as display_port's frame
        lv_obj_set_style_border_width(row, 4, st);
        lv_obj_set_style_border_color(row, lv_color_black(), st);
        lv_obj_set_style_outline_width(row, 0, st);
    }
    lv_obj_add_event_cb(row, onRowKey, LV_EVENT_CLICKED, sw);
}

// A row: the feature's name and its switch. `status` adds a second line
// (Wi-Fi: the connected network); returns the row, and that line in *statusOut.
lv_obj_t *addSwitch(lv_obj_t *parent, features::Feature f, lv_obj_t **statusOut = nullptr) {
    const features::Info &info = features::info(f);
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(row, 6, 0);
    lv_obj_set_style_radius(row, 8, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_CLICKABLE);  // only the switch reacts (no black pressed block)

    lv_obj_t *sw = lv_switch_create(row);
    ui::ignoreDrags(sw);
    lv_obj_set_size(sw, 44, 24);
    lv_obj_align(sw, statusOut ? LV_ALIGN_RIGHT_MID : LV_ALIGN_TOP_RIGHT, 0, 0);
    if (features::enabled(f)) lv_obj_add_state(sw, LV_STATE_CHECKED);
    lv_obj_add_event_cb(sw, onSwitch, LV_EVENT_VALUE_CHANGED, (void *)(uintptr_t)f);

    lv_obj_t *name = lv_label_create(row);
    lv_label_set_text(name, info.name);
    lv_obj_set_width(name, LV_PCT(75));
    lv_label_set_long_mode(name, LV_LABEL_LONG_WRAP);
    lv_obj_align(name, LV_ALIGN_TOP_LEFT, 0, 0);

    if (statusOut) {
        lv_obj_t *status = lv_label_create(row);
        lv_obj_set_style_text_font(status, &lv_font_montserrat_14, 0);
        lv_obj_set_width(status, LV_PCT(75));
        lv_label_set_long_mode(status, LV_LABEL_LONG_DOT);
        lv_label_set_text(status, "");
        lv_obj_align_to(status, name, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 2);
        *statusOut = status;
    }
    keyRow(row, sw);
    return row;
}

void onCalibrate(lv_event_t *) { startTouchCalibration(); }

const uint32_t kSleepChoices[] = {30, 60, 120, 300, 0};

void onSleepChoice(lv_event_t *e) {
    const uint16_t i = lv_dropdown_get_selected(lv_event_get_target(e));
    power::setSleepAfterSeconds(kSleepChoices[i]);
}

const uint32_t kDeepChoices[] = {3600, 4 * 3600, 12 * 3600, 0};

void onDeepChoice(lv_event_t *e) {
    const uint16_t i = lv_dropdown_get_selected(lv_event_get_target(e));
    power::setDeepSleepAfterSeconds(kDeepChoices[i]);
}


// ---------------------------------------------------------------- Wi-Fi page

lv_obj_t *root = nullptr;
bool onWifiPage = false;
bool onInfoPage = false;
lv_obj_t *wifiStatus = nullptr, *netList = nullptr;
lv_timer_t *wifiTimer = nullptr;  // the open page's timer (either page)
lv_obj_t *wifiRowStatus = nullptr;  // main page: the Wi-Fi row's second line
lv_obj_t *webRow = nullptr, *webSwitch = nullptr, *webInfo = nullptr;  // main page: SD card over Wi-Fi
bool listedScan = false;  // the list shows the finished scan
lv_obj_t *pwDialog = nullptr, *pwField = nullptr, *pwShow = nullptr;
String pwSsid;

void showMain();
void showWifi();

void onBackButton(lv_event_t *) { shell::back(); }

// Every page starts with a Back button (there is no status bar; swiping
// right also goes back).
void resetPage() {
    if (wifiTimer) lv_timer_del(wifiTimer);
    wifiTimer = nullptr;
    wifiStatus = netList = nullptr;
    wifiRowStatus = nullptr;
    webRow = webSwitch = webInfo = nullptr;
    calibrateButton = chooseButton = nullptr;
    lv_obj_clean(root);
    lv_obj_scroll_to_y(root, 0, LV_ANIM_OFF);
    lv_obj_t *b = lv_btn_create(root);
    lv_obj_set_size(b, LV_SIZE_CONTENT, 30);
    lv_obj_set_style_pad_hor(b, 10, 0);
    lv_obj_set_style_radius(b, 6, 0);
    lv_obj_add_event_cb(b, onBackButton, LV_EVENT_CLICKED, nullptr);
    lv_group_remove_obj(b);  // keys: Sym + Backspace
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, LV_SYMBOL_LEFT " Back");
    lv_obj_center(l);
    display::requestClean();
}

lv_obj_t *button(lv_obj_t *parent, const char *text, lv_event_cb_t cb, void *data = nullptr) {
    lv_obj_t *b = lv_btn_create(parent);
    lv_obj_set_size(b, LV_PCT(100), 36);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, data);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    return b;
}

String statusText() {
    if (net::scanning()) return "Looking for networks...";
    const String name = net::ssid();
    switch (net::link()) {
        case net::Link::Connected: return "Connected to " + name;
        case net::Link::Connecting: return "Connecting to " + name + "...";
        case net::Link::Failed: return "Could not connect to " + name + ". Check the password.";
        case net::Link::NoNetwork: return "Not connected. Choose a network.";
        default: return "Wi-Fi is off.";
    }
}

void closePassword() {
    ui::closeModal(pwDialog);
    pwDialog = pwField = pwShow = nullptr;
    display::requestClean();
}

void connect(const String &ssid, const String &password) {
    net::connectTo(ssid, password);
    closePassword();
    if (wifiStatus) lv_label_set_text(wifiStatus, statusText().c_str());
}

void onPwConnect(lv_event_t *) {
    if (pwField) connect(pwSsid, lv_textarea_get_text(pwField));
}

void onPwCancel(lv_event_t *) { closePassword(); }

void onPwShow(lv_event_t *) {
    const bool hidden = lv_textarea_get_password_mode(pwField);
    lv_textarea_set_password_mode(pwField, !hidden);
    lv_label_set_text(lv_obj_get_child(pwShow, 0), hidden ? "Hide password" : "Show password");
}

void askPassword(const String &ssid) {
    if (pwDialog) return;
    pwSsid = ssid;
    pwDialog = lv_obj_create(lv_layer_top());
    lv_obj_set_size(pwDialog, 228, LV_SIZE_CONTENT);
    lv_obj_align(pwDialog, LV_ALIGN_TOP_MID, 0, 30);
    lv_obj_set_style_border_width(pwDialog, 3, 0);
    lv_obj_set_style_radius(pwDialog, 12, 0);
    lv_obj_set_style_pad_all(pwDialog, 10, 0);
    lv_obj_set_style_pad_gap(pwDialog, 8, 0);
    lv_obj_set_flex_flow(pwDialog, LV_FLEX_FLOW_COLUMN);
    ui::pushModal(pwDialog, closePassword);
    lv_obj_t *l = lv_label_create(pwDialog);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
    lv_label_set_text_fmt(l, "Password for %s", ssid.c_str());
    pwField = lv_textarea_create(pwDialog);
    lv_obj_set_width(pwField, LV_PCT(100));
    lv_textarea_set_one_line(pwField, true);
    lv_textarea_set_max_length(pwField, 63);
    lv_textarea_set_password_mode(pwField, true);
    lv_textarea_set_password_show_time(pwField, 0);  // no delayed redraws
    lv_obj_set_style_anim_time(pwField, 0, LV_PART_CURSOR);
    lv_obj_add_event_cb(pwField, onPwConnect, LV_EVENT_READY, nullptr);
    lv_obj_t *hint = ui::note(pwDialog, "Enter connects, Sym + Backspace cancels.");
    lv_obj_set_style_text_font(hint, &lv_font_montserrat_14, 0);
    pwShow = button(pwDialog, "Show password", onPwShow);  // touch only: keys type into the field
    lv_group_remove_obj(pwShow);
    lv_group_remove_obj(button(pwDialog, LV_SYMBOL_WIFI "  Connect", onPwConnect));
    lv_group_remove_obj(button(pwDialog, "Cancel", onPwCancel));
    lv_group_focus_obj(pwField);
    display::requestClean();
}

void onNetwork(lv_event_t *e) {
    const auto *n = (const net::Network *)lv_event_get_user_data(e);
    if (n->open) connect(n->ssid, "");
    else askPassword(n->ssid);
}

std::vector<net::Network> shown;  // what the list buttons point at

void fillList() {
    lv_obj_clean(netList);
    shown = net::networks();
    for (const net::Network &n : shown) {
        lv_obj_t *b = lv_btn_create(netList);
        lv_obj_set_size(b, LV_PCT(100), 34);
        lv_obj_set_style_pad_hor(b, 6, 0);
        lv_obj_set_style_radius(b, 6, 0);
        lv_obj_add_event_cb(b, onNetwork, LV_EVENT_CLICKED, (void *)&n);
        lv_obj_t *name = lv_label_create(b);
        lv_label_set_long_mode(name, LV_LABEL_LONG_DOT);
        lv_obj_set_width(name, 150);
        const bool current = n.ssid == net::ssid();
        lv_label_set_text_fmt(name, "%s%s", current ? LV_SYMBOL_OK " " : "", n.ssid.c_str());
        lv_obj_align(name, LV_ALIGN_LEFT_MID, 0, 0);
        lv_obj_t *info = lv_label_create(b);
        lv_obj_set_style_text_font(info, &lv_font_montserrat_14, 0);
        const int pct = constrain(2 * (n.rssi + 100), 0, 100);
        lv_label_set_text_fmt(info, "%s%d%%", n.open ? "open " : "", pct);
        lv_obj_align(info, LV_ALIGN_RIGHT_MID, 0, 0);
    }
    if (shown.empty()) ui::note(netList, net::scanning() ? "" : "No networks found.");
    display::requestClean();
}

void onWifiTick(lv_timer_t *) {
    if (!wifiStatus) return;
    const String t = statusText();
    if (t != lv_label_get_text(wifiStatus)) lv_label_set_text(wifiStatus, t.c_str());
    if (!listedScan && !net::scanning()) {
        listedScan = true;
        fillList();
    }
}

void onRescan(lv_event_t *) {
    net::startScan();
    listedScan = false;
    onWifiTick(nullptr);
}

void showWifi() {
    onWifiPage = true;
    resetPage();
    ui::section(root, LV_SYMBOL_WIFI "  Wi-Fi network");
    wifiStatus = ui::note(root, "");
    button(root, LV_SYMBOL_REFRESH "  Scan again", onRescan);
    netList = lv_obj_create(root);
    lv_obj_remove_style_all(netList);
    lv_obj_set_size(netList, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(netList, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(netList, 6, 0);
    lv_obj_clear_flag(netList, LV_OBJ_FLAG_CLICKABLE);
    wifiTimer = lv_timer_create(onWifiTick, 1000, nullptr);
    onRescan(nullptr);
}


void setText(lv_obj_t *label, const String &t) {
    if (label && t != lv_label_get_text(label)) lv_label_set_text(label, t.c_str());
}

// Showing or hiding something moves the layout: that needs a clean refresh
// (a partial one leaves smudges). Only toggles and text changes go partial.
void setShown(lv_obj_t *o, bool on) {
    if (!o || on == !lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return;
    if (on) lv_obj_clear_flag(o, LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    display::requestClean();
}

// The Wi-Fi line, and SD card over Wi-Fi: offered only while Wi-Fi is connected.
void onMainTick(lv_timer_t *) {
    if (!wifiRowStatus) return;
    const net::Link l = net::link();
    setText(wifiRowStatus, l == net::Link::Connected    ? net::ssid()
                           : l == net::Link::Connecting ? String("Connecting...")
                                                        : String("Disconnected"));
    setShown(webRow, net::connected());
    const bool on = webfiles::active();
    if (webSwitch && on != lv_obj_has_state(webSwitch, LV_STATE_CHECKED)) {
        if (on) lv_obj_add_state(webSwitch, LV_STATE_CHECKED);
        else lv_obj_clear_state(webSwitch, LV_STATE_CHECKED);
    }
    setShown(webInfo, on && net::connected());
    if (on) {
        setText(webInfo, "Open " + webfiles::address() + "\nor " + webfiles::ip() + "\nUser: tdeck   Password: " +
                             webfiles::password());
    }
}

void onWebSwitch(lv_event_t *e) {
    if (lv_obj_has_state(lv_event_get_target(e), LV_STATE_CHECKED)) webfiles::start();
    else webfiles::stop();
    onMainTick(nullptr);
}

// SD card over Wi-Fi row: a switch (not a saved feature: it starts fresh each time).
void addWebRow(lv_obj_t *parent) {
    webRow = lv_obj_create(parent);
    lv_obj_set_size(webRow, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(webRow, 6, 0);
    lv_obj_set_style_radius(webRow, 8, 0);
    lv_obj_clear_flag(webRow, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_clear_flag(webRow, LV_OBJ_FLAG_CLICKABLE);
    webSwitch = lv_switch_create(webRow);
    ui::ignoreDrags(webSwitch);
    lv_obj_set_size(webSwitch, 44, 24);
    lv_obj_align(webSwitch, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_add_event_cb(webSwitch, onWebSwitch, LV_EVENT_VALUE_CHANGED, nullptr);
    keyRow(webRow, webSwitch);
    lv_obj_t *name = lv_label_create(webRow);
    lv_label_set_text(name, "SD card over Wi-Fi");
    lv_obj_set_width(name, LV_PCT(75));
    lv_label_set_long_mode(name, LV_LABEL_LONG_WRAP);
    lv_obj_align(name, LV_ALIGN_TOP_LEFT, 0, 0);
    webInfo = lv_label_create(webRow);
    lv_obj_set_style_text_font(webInfo, &lv_font_montserrat_14, 0);
    lv_obj_set_width(webInfo, LV_PCT(100));
    lv_label_set_long_mode(webInfo, LV_LABEL_LONG_WRAP);
    lv_label_set_text(webInfo, "");
    lv_obj_align_to(webInfo, name, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 4);
    lv_obj_add_flag(webInfo, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(webRow, LV_OBJ_FLAG_HIDDEN);
}

// Information: what the System app used to show, as a Settings page. It is
// built into its own container so its timer goes when the page is cleared.
void onInfo(lv_event_t *) {
    onInfoPage = true;
    resetPage();
    lv_obj_t *box = lv_obj_create(root);
    lv_obj_remove_style_all(box);
    lv_obj_set_size(box, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_gap(box, 6, 0);
    lv_obj_clear_flag(box, LV_OBJ_FLAG_CLICKABLE);
    buildSystem(box);
}

void onWifiRow(lv_event_t *) {
    lv_indev_t *indev = lv_indev_get_act();
    if (!indev || lv_indev_get_type(indev) != LV_INDEV_TYPE_POINTER) return;  // keys: onRowKey
    if (features::enabled(features::Wifi)) showWifi();  // off: nothing to choose from
}

void onChoose(lv_event_t *) { showWifi(); }

const char *help() {
    if (onWifiPage)
        return "Space / Backspace\tMove\nEnter\tConnect to the network\nSym + Backspace\tBack";
    if (onInfoPage) return "Space / Backspace\tTurn the page\nSym + Backspace\tBack";
    return "Space / Backspace\tMove\nEnter\tSwitch the setting, open a list\n"
           "In a list\tSpace / Backspace choose, Enter picks,\n\tSym + Backspace leaves it unchanged\n"
           "Choose network\tShown while Wi-Fi is on\nSym + Backspace\tBack";
}

bool onBack() {
    if (pwDialog) {
        closePassword();
        return true;
    }
    if (onWifiPage || onInfoPage) {
        showMain();
        return true;
    }
    return false;
}

void onDeleted(lv_event_t *) {
    if (wifiTimer) lv_timer_del(wifiTimer);
    wifiTimer = nullptr;
    if (pwDialog) lv_obj_del(pwDialog);
    pwDialog = pwField = pwShow = nullptr;
    root = nullptr;
    net::release();
}

}  // namespace

void buildSettings(lv_obj_t *content) {
    root = content;
    net::acquire();  // Wi-Fi up while Settings is open (status, network list, SD card over Wi-Fi)
    lv_obj_add_event_cb(content, onDeleted, LV_EVENT_DELETE, nullptr);
    shell::setBackHandler(onBack);
    shell::setHelp(help);
    showMain();
}

namespace {

void showMain() {
    onWifiPage = false;
    onInfoPage = false;
    resetPage();
    lv_obj_t *content = root;
    ui::section(content, "Connections");
    {
        // Tapping the row (not the switch) opens the network picker; with
        // keys Enter flips Wi-Fi and "Choose network" (while on) opens it.
        lv_obj_t *row = addSwitch(content, features::Wifi, &wifiRowStatus);
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(row, lv_color_white(), LV_STATE_PRESSED);
        lv_obj_set_style_text_color(row, lv_color_black(), LV_STATE_PRESSED);
        lv_obj_add_event_cb(row, onWifiRow, LV_EVENT_CLICKED, nullptr);
        ui::ignoreDrags(row);
        chooseButton = button(content, LV_SYMBOL_WIFI "  Choose network", onChoose);
        if (!features::enabled(features::Wifi)) lv_obj_add_flag(chooseButton, LV_OBJ_FLAG_HIDDEN);
        addWebRow(content);
        onMainTick(nullptr);
        wifiTimer = lv_timer_create(onMainTick, 2000, nullptr);
    }
    ui::section(content, "Keyboard");
    addSwitch(content, features::KeyBacklight);

    ui::section(content, "Power");
    ui::note(content, "Sleep after");
    lv_obj_t *dd = ui::dropdown(content, "30 seconds\n1 minute\n2 minutes\n5 minutes\nNever");
    for (int i = 0; i < 5; i++)
        if (kSleepChoices[i] == power::sleepAfterSeconds()) lv_dropdown_set_selected(dd, i);
    lv_obj_add_event_cb(dd, onSleepChoice, LV_EVENT_VALUE_CHANGED, nullptr);
    ui::note(content, "Then deep sleep after (uses less battery, slower to wake)");
    lv_obj_t *deep = ui::dropdown(content, "1 hour\n4 hours\n12 hours\nNever");
    for (int i = 0; i < 4; i++)
        if (kDeepChoices[i] == power::deepSleepAfterSeconds()) lv_dropdown_set_selected(deep, i);
    lv_obj_add_event_cb(deep, onDeepChoice, LV_EVENT_VALUE_CHANGED, nullptr);

    ui::section(content, "Information");
    {
        lv_obj_t *b = lv_btn_create(content);
        lv_obj_set_width(b, LV_PCT(100));
        lv_obj_add_event_cb(b, onInfo, LV_EVENT_CLICKED, nullptr);
        ui::ignoreDrags(b);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, LV_SYMBOL_LIST "  Battery, memory, uptime");
        lv_obj_center(l);
    }

    ui::section(content, "Touch");
    addSwitch(content, features::Touch);
    {
        int dx, dy;
        input::touchOffset(dx, dy);
        lv_obj_t *b = calibrateButton = lv_btn_create(content);
        if (!features::enabled(features::Touch)) lv_obj_add_flag(b, LV_OBJ_FLAG_HIDDEN);
        lv_obj_set_width(b, LV_PCT(100));
        lv_obj_add_event_cb(b, onCalibrate, LV_EVENT_CLICKED, nullptr);
        ui::ignoreDrags(b);
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text_fmt(l, "Calibrate touch (now %d, %d)", dx, dy);
        lv_obj_center(l);
    }
}

}  // namespace

}  // namespace os::apps
