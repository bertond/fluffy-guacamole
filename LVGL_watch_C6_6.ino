#include <Wire.h>
#include <Arduino.h>
#include <WiFi.h>
#include <time.h>
#include <lvgl.h>
#include "Arduino_GFX_Library.h"
#include "Arduino_DriveBus_Library.h"
#include "lv_conf.h"
#include <demos/lv_demos.h>
#include "SensorPCF85063.hpp"
#include "XPowersLib.h" 
#include "HWCDC.h"
#include <driver/i2s_std.h>

HWCDC USBSerial;

// --- HARDWARE CONFIGURATION ---
#define XPOWERS_CHIP_AXP2101
#define BOOT_BUTTON 9 // Boot button for Waveshare C6
#define PMU_IRQ_PIN 3 // AXP2101 IRQ is typically on GPIO 3
i2s_chan_handle_t tx_handle;

// Display Pins (QSPI)
#define LCD_SDIO0 1
#define LCD_SDIO1 2
#define LCD_SDIO2 3
#define LCD_SDIO3 4
#define LCD_SCLK 0
#define LCD_CS 5
#define LCD_RESET 11
#define LCD_WIDTH 410
#define LCD_HEIGHT 502

// I2C Pins (Touch, RTC, PMU)
#define IIC_SDA 8
#define IIC_SCL 7
#define TP_INT 15
#define TP_RESET 10

// WiFi Credentials
const char* ssid = "Down_by_the_river_glen";
const char* password = "notsurewhat22!";

// Timezone for Vancouver, BC
const char* ntpServer = "pool.ntp.org";
const char* tzVancouver = "PST8PDT,M3.2.0,M11.1.0";

// Global Objects
XPowersLibInterface *power = NULL; 
uint32_t screenWidth, screenHeight, bufSize;
lv_display_t *disp;
lv_color_t *disp_draw_buf = NULL;

// --- UI Globals ---
lv_obj_t *screen_clock = NULL; 
lv_obj_t *screen_2 = NULL;
lv_obj_t *screen_3 = NULL;
lv_obj_t *screen_4 = NULL;

lv_obj_t *clock_face = NULL;
lv_obj_t *hour_hand = NULL;
lv_obj_t *min_hand = NULL;
lv_obj_t *sec_hand = NULL;

// WiFi Status UI
lv_obj_t *wifi_icons[4];
lv_obj_t *wifi_strikes[4];
lv_obj_t *rssi_labels[4];
lv_obj_t *rssi_strikes[4];
int wifi_obj_count = 0;

bool show_rssi = true; // Global toggle for RSSI display

// DATE UI Globals
lv_obj_t *date_box = NULL;
lv_obj_t *date_label = NULL;

lv_point_precise_t hour_pts[2];
lv_point_precise_t min_pts[2];
lv_point_precise_t sec_pts[2];

// Geometry for 410x502 display
#define CLOCK_CENTER_X 205
#define CLOCK_CENTER_Y 251
#define HAND_HOUR_LEN  90
#define HAND_MIN_LEN   140
#define HAND_SEC_LEN   160

SensorPCF85063 rtc;

// Timing Variables
uint32_t lastMillis = 0;
uint32_t lastPowerMillis = 0; 
bool adcActive = true; 

// --- DISPLAY & TOUCH DRIVERS ---
Arduino_DataBus *bus = new Arduino_ESP32QSPI(LCD_CS, LCD_SCLK, LCD_SDIO0, LCD_SDIO1, LCD_SDIO2, LCD_SDIO3);
Arduino_GFX *gfx = new Arduino_CO5300(bus, LCD_RESET, 0, LCD_WIDTH, LCD_HEIGHT, 22, 0, 0, 0);
std::shared_ptr<Arduino_IIC_DriveBus> IIC_Bus = std::make_shared<Arduino_HWIIC>(IIC_SDA, IIC_SCL, &Wire);

void Arduino_IIC_Touch_Interrupt(void);
std::unique_ptr<Arduino_IIC> FT3168(new Arduino_FT3x68(IIC_Bus, FT3168_DEVICE_ADDRESS, DRIVEBUS_DEFAULT_VALUE, TP_INT, Arduino_IIC_Touch_Interrupt));
void Arduino_IIC_Touch_Interrupt(void) { FT3168->IIC_Interrupt_Flag = true; }

uint32_t millis_cb(void) { return millis(); }

void my_disp_flush(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map) {
  uint32_t w = lv_area_get_width(area);
  uint32_t h = lv_area_get_height(area);
  gfx->draw16bitRGBBitmap(area->x1, area->y1, (uint16_t *)px_map, w, h);
  lv_disp_flush_ready(disp);
}

// --- POWER ROUTINES ---
void adcOn() {
  if (!power) return;
  power->enableBattDetection();
  power->enableVbusVoltageMeasure();
  power->enableBattVoltageMeasure();
  power->enableSystemVoltageMeasure();
  USBSerial.println(">>> Power ADC Systems: ON");
}

void my_touchpad_read(lv_indev_t *indev, lv_indev_data_t *data) {
  if (FT3168->IIC_Interrupt_Flag) {
    FT3168->IIC_Interrupt_Flag = false;
    int32_t touchX = FT3168->IIC_Read_Device_Value(FT3168->Arduino_IIC_Touch::Value_Information::TOUCH_COORDINATE_X);
    int32_t touchY = FT3168->IIC_Read_Device_Value(FT3168->Arduino_IIC_Touch::Value_Information::TOUCH_COORDINATE_Y);
    if (touchX >= 0 && touchY >= 0) {
        data->state = LV_INDEV_STATE_PR;
        data->point.x = touchX;
        data->point.y = touchY;
    } else { data->state = LV_INDEV_STATE_REL; }
  } else { data->state = LV_INDEV_STATE_REL; }
}

void rounder_event_cb(lv_event_t *e) {
  lv_area_t *area = (lv_area_t *)lv_event_get_param(e);
  area->x1 = (area->x1 / 4) * 4;
  area->y1 = (area->y1 / 4) * 4;
  area->x2 = ((area->x2 + 3) / 4) * 4 - 1;
  area->y2 = ((area->y2 + 3) / 4) * 4 - 1;
}

// --- WIFI STATUS UPDATE ---
void updateWifiIcon() {
    bool isConnected = (WiFi.status() == WL_CONNECTED);
    int32_t rssi = isConnected ? WiFi.RSSI() : 0;

    for (int i = 0; i < wifi_obj_count; i++) {
        if (!wifi_icons[i]) continue;

        // Update WiFi Icon logic
        if (isConnected) {
            lv_obj_set_style_text_color(wifi_icons[i], lv_color_hex(0xFFFFFF), 0);
            lv_obj_add_flag(wifi_strikes[i], LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_set_style_text_color(wifi_icons[i], lv_color_hex(0x555555), 0);
            lv_obj_remove_flag(wifi_strikes[i], LV_OBJ_FLAG_HIDDEN);
        }

        // Update RSSI logic
        if (show_rssi) {
            lv_obj_add_flag(rssi_strikes[i], LV_OBJ_FLAG_HIDDEN);
            if (isConnected) {
                lv_label_set_text_fmt(rssi_labels[i], "%d dBm", (int)rssi);
                lv_obj_set_style_text_color(rssi_labels[i], lv_color_hex(0xFFFFFF), 0);
            } else {
                lv_label_set_text(rssi_labels[i], "---");
                lv_obj_set_style_text_color(rssi_labels[i], lv_color_hex(0x555555), 0);
            }
        } else {
            // RSSI switched OFF: Show dashes and the red line
            lv_label_set_text(rssi_labels[i], "---");
            lv_obj_set_style_text_color(rssi_labels[i], lv_color_hex(0x555555), 0);
            lv_obj_remove_flag(rssi_strikes[i], LV_OBJ_FLAG_HIDDEN);
        }
    }
}

static void wifi_switch_event_cb(lv_event_t * e) {
    lv_obj_t * obj = (lv_obj_t *)lv_event_get_target(e);
    if(lv_obj_has_state(obj, LV_STATE_CHECKED)) {
        USBSerial.println(">>> WiFi Switching: ON");
        WiFi.mode(WIFI_STA);
        WiFi.begin(ssid, password);
    } else {
        USBSerial.println(">>> WiFi Switching: OFF (Modem Disabled)");
        WiFi.disconnect(true);
        WiFi.mode(WIFI_OFF);
    }
}

static void rssi_switch_event_cb(lv_event_t * e) {
    lv_obj_t * obj = (lv_obj_t *)lv_event_get_target(e);
    show_rssi = lv_obj_has_state(obj, LV_STATE_CHECKED);
    USBSerial.printf(">>> RSSI Display: %s\n", show_rssi ? "ON" : "OFF");
    updateWifiIcon(); // Immediate update
}

// --- CLOCK UPDATES ---
void updateClockHands(int h, int m, int s, int day) {
    if (!screen_clock || !hour_hand) return;
    float angle_sec = (s / 60.0f) * 2.0f * PI - (PI / 2.0f);
    float angle_min = (m / 60.0f) * 2.0f * PI - (PI / 2.0f);
    float angle_hour = ((h % 12 + m / 60.0f) / 12.0f) * 2.0f * PI - (PI / 2.0f);
    sec_pts[0] = {(int32_t)CLOCK_CENTER_X, (int32_t)CLOCK_CENTER_Y};
    sec_pts[1].x = CLOCK_CENTER_X + (int)(cos(angle_sec) * HAND_SEC_LEN);
    sec_pts[1].y = CLOCK_CENTER_Y + (int)(sin(angle_sec) * HAND_SEC_LEN);
    lv_line_set_points(sec_hand, sec_pts, 2);
    min_pts[0] = {(int32_t)CLOCK_CENTER_X, (int32_t)CLOCK_CENTER_Y};
    min_pts[1].x = CLOCK_CENTER_X + (int)(cos(angle_min) * HAND_MIN_LEN);
    min_pts[1].y = CLOCK_CENTER_Y + (int)(sin(angle_min) * HAND_MIN_LEN);
    lv_line_set_points(min_hand, min_pts, 2);
    hour_pts[0] = {(int32_t)CLOCK_CENTER_X, (int32_t)CLOCK_CENTER_Y};
    hour_pts[1].x = CLOCK_CENTER_X + (int)(cos(angle_hour) * HAND_HOUR_LEN);
    hour_pts[1].y = CLOCK_CENTER_Y + (int)(sin(angle_hour) * HAND_HOUR_LEN);
    lv_line_set_points(hour_hand, hour_pts, 2);
    if(date_label) lv_label_set_text_fmt(date_label, "%02d", day);
}

// --- NAVIGATION EVENTS ---
static void load_clock(lv_event_t * e) { lv_screen_load(screen_clock); }
static void load_screen2(lv_event_t * e) { lv_screen_load(screen_2); }
static void load_screen3(lv_event_t * e) { lv_screen_load(screen_3); }
static void load_screen4(lv_event_t * e) { lv_screen_load(screen_4); }

void add_wifi_to_screen(lv_obj_t * parent) {
    if (wifi_obj_count >= 4) return;

    // WiFi Icon Label (Top Right)
    wifi_icons[wifi_obj_count] = lv_label_create(parent);
    lv_label_set_text(wifi_icons[wifi_obj_count], LV_SYMBOL_WIFI);
    lv_obj_set_style_text_color(wifi_icons[wifi_obj_count], lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(wifi_icons[wifi_obj_count], &lv_font_montserrat_24, 0);
    lv_obj_align(wifi_icons[wifi_obj_count], LV_ALIGN_TOP_RIGHT, -45, 40);

    wifi_strikes[wifi_obj_count] = lv_obj_create(parent);
    lv_obj_set_size(wifi_strikes[wifi_obj_count], 28, 3);
    lv_obj_set_style_bg_color(wifi_strikes[wifi_obj_count], lv_color_hex(0xFF0000), 0);
    lv_obj_set_style_border_width(wifi_strikes[wifi_obj_count], 0, 0);
    lv_obj_set_style_radius(wifi_strikes[wifi_obj_count], 2, 0);
    lv_obj_align_to(wifi_strikes[wifi_obj_count], wifi_icons[wifi_obj_count], LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_transform_rotation(wifi_strikes[wifi_obj_count], 450, 0);
    lv_obj_add_flag(wifi_strikes[wifi_obj_count], LV_OBJ_FLAG_HIDDEN);

    // RSSI Label (Top Left)
    rssi_labels[wifi_obj_count] = lv_label_create(parent);
    lv_label_set_text(rssi_labels[wifi_obj_count], "---");
    lv_obj_set_style_text_color(rssi_labels[wifi_obj_count], lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(rssi_labels[wifi_obj_count], &lv_font_montserrat_18, 0);
    lv_obj_align(rssi_labels[wifi_obj_count], LV_ALIGN_TOP_LEFT, 45, 42); // Adjust for curves

    rssi_strikes[wifi_obj_count] = lv_obj_create(parent);
    lv_obj_set_size(rssi_strikes[wifi_obj_count], 65, 3);
    lv_obj_set_style_bg_color(rssi_strikes[wifi_obj_count], lv_color_hex(0xFF0000), 0);
    lv_obj_set_style_border_width(rssi_strikes[wifi_obj_count], 0, 0);
    lv_obj_set_style_radius(rssi_strikes[wifi_obj_count], 2, 0);
    lv_obj_align_to(rssi_strikes[wifi_obj_count], rssi_labels[wifi_obj_count], LV_ALIGN_CENTER, 0, 0);
    lv_obj_set_style_transform_rotation(rssi_strikes[wifi_obj_count], 150, 0); // Slight angle
    lv_obj_add_flag(rssi_strikes[wifi_obj_count], LV_OBJ_FLAG_HIDDEN);

    wifi_obj_count++;
}

// --- UI BUILDERS ---
void build_screen_4() {
    screen_4 = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(screen_4, lv_color_hex(0x000000), 0);
    add_wifi_to_screen(screen_4);
    lv_obj_t * label = lv_label_create(screen_4);
    lv_label_set_text(label, "Screen 4 - Sliders");
    lv_obj_set_style_text_color(label, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_24, 0);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, 30);
    int num_sliders = 6;
    int knob_width = 40;
    int start_x = knob_width / 2;
    int end_x = 410 - (knob_width / 2);
    float spacing = (float)(end_x - start_x) / (num_sliders - 1);
    for(int i = 0; i < num_sliders; i++) {
        lv_obj_t * slider = lv_slider_create(screen_4);
        lv_obj_set_size(slider, 4, 300); 
        int posX = start_x + (int)(i * spacing);
        lv_obj_align(slider, LV_ALIGN_TOP_LEFT, posX - 2, 110);
        lv_obj_set_style_bg_color(slider, lv_color_hex(0x0000FF), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_MAIN);
        lv_obj_set_style_bg_color(slider, lv_color_hex(0x0000FF), LV_PART_INDICATOR);
        lv_obj_set_style_bg_opa(slider, LV_OPA_COVER, LV_PART_INDICATOR);
        lv_obj_set_style_radius(slider, 0, LV_PART_KNOB);
        lv_obj_set_style_width(slider, knob_width, LV_PART_KNOB);
        lv_obj_set_style_height(slider, 4, LV_PART_KNOB);
        lv_obj_set_style_bg_color(slider, lv_color_hex(0xFFFFFF), LV_PART_KNOB);
        lv_obj_set_ext_click_area(slider, 20); 
    }
    lv_obj_t * btn_back = lv_button_create(screen_4);
    lv_obj_set_size(btn_back, 70, 50);
    lv_obj_align(btn_back, LV_ALIGN_BOTTOM_LEFT, 20, -20);
    lv_obj_add_event_cb(btn_back, load_screen3, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lbl = lv_label_create(btn_back);
    lv_label_set_text(lbl, LV_SYMBOL_LEFT);
    lv_obj_center(lbl);
}

void build_screen_3() {
    screen_3 = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(screen_3, lv_color_hex(0x000000), 0);
    add_wifi_to_screen(screen_3);
    lv_obj_t * label = lv_label_create(screen_3);
    lv_label_set_text(label, "Screen 3");
    lv_obj_set_style_text_color(label, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_24, 0);
    lv_obj_center(label);
    lv_obj_t * btn_back = lv_button_create(screen_3);
    lv_obj_set_size(btn_back, 70, 50);
    lv_obj_align(btn_back, LV_ALIGN_BOTTOM_LEFT, 20, -20);
    lv_obj_add_event_cb(btn_back, load_screen2, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lbl_b = lv_label_create(btn_back);
    lv_label_set_text(lbl_b, LV_SYMBOL_LEFT);
    lv_obj_center(lbl_b);
    lv_obj_t * btn_next = lv_button_create(screen_3);
    lv_obj_set_size(btn_next, 70, 50);
    lv_obj_align(btn_next, LV_ALIGN_BOTTOM_RIGHT, -20, -20);
    lv_obj_add_event_cb(btn_next, load_screen4, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lbl_n = lv_label_create(btn_next);
    lv_label_set_text(lbl_n, LV_SYMBOL_RIGHT);
    lv_obj_center(lbl_n);
}

void build_screen_2() {
    screen_2 = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(screen_2, lv_color_hex(0x000000), 0);
    add_wifi_to_screen(screen_2);

    lv_obj_t * label = lv_label_create(screen_2);
    lv_label_set_text(label, "Settings");
    lv_obj_set_style_text_color(label, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(label, &lv_font_montserrat_24, 0);
    lv_obj_align(label, LV_ALIGN_TOP_MID, 0, 80);

    // Switch 1: WiFi Power
    lv_obj_t * sw_wifi = lv_switch_create(screen_2);
    lv_obj_set_size(sw_wifi, 60, 30);
    lv_obj_align(sw_wifi, LV_ALIGN_BOTTOM_LEFT, 45, -85); 
    lv_obj_add_event_cb(sw_wifi, wifi_switch_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_state(sw_wifi, LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(sw_wifi, lv_palette_main(LV_PALETTE_GREEN), LV_PART_INDICATOR | LV_STATE_CHECKED);

    // Switch 2: RSSI Display Toggle
    lv_obj_t * sw_rssi = lv_switch_create(screen_2);
    lv_obj_set_size(sw_rssi, 60, 30);
    // Positioned slightly above Switch 1
    lv_obj_align(sw_rssi, LV_ALIGN_BOTTOM_LEFT, 45, -135); 
    lv_obj_add_event_cb(sw_rssi, rssi_switch_event_cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_state(sw_rssi, LV_STATE_CHECKED); // Default ON
    lv_obj_set_style_bg_color(sw_rssi, lv_palette_main(LV_PALETTE_BLUE), LV_PART_INDICATOR | LV_STATE_CHECKED);

    lv_obj_t * btn_back = lv_button_create(screen_2);
    lv_obj_set_size(btn_back, 70, 50);
    lv_obj_align(btn_back, LV_ALIGN_BOTTOM_LEFT, 20, -20);
    lv_obj_add_event_cb(btn_back, load_clock, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lbl_b = lv_label_create(btn_back);
    lv_label_set_text(lbl_b, LV_SYMBOL_LEFT);
    lv_obj_center(lbl_b);

    lv_obj_t * btn_next = lv_button_create(screen_2);
    lv_obj_set_size(btn_next, 70, 50);
    lv_obj_align(btn_next, LV_ALIGN_BOTTOM_RIGHT, -20, -20);
    lv_obj_add_event_cb(btn_next, load_screen3, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lbl_n = lv_label_create(btn_next);
    lv_label_set_text(lbl_n, LV_SYMBOL_RIGHT);
    lv_obj_center(lbl_n);
}

void build_clock_screen() {
    screen_clock = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(screen_clock, lv_color_hex(0x000000), 0);
    add_wifi_to_screen(screen_clock);
    clock_face = lv_obj_create(screen_clock);
    lv_obj_set_size(clock_face, 380, 380);
    lv_obj_center(clock_face);
    lv_obj_set_style_bg_color(clock_face, lv_color_hex(0x111111), 0);
    lv_obj_set_style_border_color(clock_face, lv_color_hex(0x333333), 0);
    lv_obj_set_style_border_width(clock_face, 4, 0);
    lv_obj_set_style_radius(clock_face, LV_RADIUS_CIRCLE, 0);
    lv_obj_remove_flag(clock_face, LV_OBJ_FLAG_SCROLLABLE);
    for (int i = 1; i <= 12; i++) {
        lv_obj_t * lbl = lv_label_create(clock_face);
        lv_label_set_text_fmt(lbl, "%d", i);
        lv_obj_set_style_text_color(lbl, lv_color_hex(0xFFFFFF), 0);
        lv_obj_set_style_text_font(lbl, &lv_font_montserrat_32, 0);
        float angle_rad = (i * 30.0f - 90.0f) * PI / 180.0f;
        lv_obj_align(lbl, LV_ALIGN_CENTER, (int)(cos(angle_rad) * 155), (int)(sin(angle_rad) * 155));
    }
    date_box = lv_obj_create(clock_face);
    lv_obj_set_size(date_box, 56, 44); 
    lv_obj_align(date_box, LV_ALIGN_CENTER, 105, 0); 
    lv_obj_set_style_bg_color(date_box, lv_color_hex(0x222222), 0);
    lv_obj_set_style_radius(date_box, 4, 0); 
    lv_obj_remove_flag(date_box, LV_OBJ_FLAG_SCROLLABLE);
    date_label = lv_label_create(date_box);
    lv_label_set_text(date_label, "01");
    lv_obj_set_style_text_color(date_label, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_text_font(date_label, &lv_font_montserrat_24, 0);
    lv_obj_center(date_label);
    hour_hand = lv_line_create(screen_clock);
    lv_obj_set_style_line_width(hour_hand, 10, 0);
    lv_obj_set_style_line_color(hour_hand, lv_color_hex(0xFFFFFF), 0);
    min_hand = lv_line_create(screen_clock);
    lv_obj_set_style_line_width(min_hand, 6, 0);
    lv_obj_set_style_line_color(min_hand, lv_color_hex(0xCCCCCC), 0);
    sec_hand = lv_line_create(screen_clock);
    lv_obj_set_style_line_width(sec_hand, 3, 0);
    lv_obj_set_style_line_color(sec_hand, lv_color_hex(0xFF0000), 0);
    lv_obj_t * dot = lv_obj_create(screen_clock);
    lv_obj_set_size(dot, 16, 16);
    lv_obj_set_style_bg_color(dot, lv_color_hex(0xFF0000), 0);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_center(dot);
    lv_obj_t * btn_next = lv_button_create(screen_clock);
    lv_obj_set_size(btn_next, 70, 50);
    lv_obj_align(btn_next, LV_ALIGN_BOTTOM_RIGHT, -20, -20);
    lv_obj_add_event_cb(btn_next, load_screen2, LV_EVENT_CLICKED, NULL);
    lv_obj_t * lbl_n = lv_label_create(btn_next);
    lv_label_set_text(lbl_n, LV_SYMBOL_RIGHT);
    lv_obj_center(lbl_n);
}

void setup() {
  USBSerial.begin(115200);
  delay(3000); 
  USBSerial.println("--- BOOT SEQUENCE STARTED ---");
  
  pinMode(BOOT_BUTTON, INPUT_PULLUP);
  pinMode(PMU_IRQ_PIN, INPUT_PULLUP);

  USBSerial.printf("[1] Initializing Wire (SDA: %d, SCL: %d)...\n", IIC_SDA, IIC_SCL);
  Wire.begin(IIC_SDA, IIC_SCL, 100000); 

  USBSerial.println("[2] Scanning I2C Bus...");
  int nDevices = 0;
  for(byte address = 1; address < 127; address++ ) {
    Wire.beginTransmission(address);
    if (Wire.endTransmission() == 0) nDevices++;
  }
  USBSerial.printf("    -> Found %d devices.\n", nDevices);

  USBSerial.println("[3] Initializing Power Management...");
  power = new XPowersAXP2101(Wire);
  if (power->init()) {
    USBSerial.println("    -> Power Init SUCCESS.");
    power->setPowerKeyPressOnTime(XPOWERS_POWERON_128MS); 
    power->setPowerKeyPressOffTime(XPOWERS_POWEROFF_4S);
    if (adcActive) adcOn(); 
  }

  USBSerial.println("[4] Initializing Display...");
  pinMode(LCD_RESET, OUTPUT);
  digitalWrite(LCD_RESET, HIGH); delay(100);
  gfx->begin();
  gfx->fillScreen(RGB565_BLACK);

  USBSerial.println("[5] Initializing Touch...");
  FT3168->begin();

  USBSerial.println("[6] Initializing RTC...");
  rtc.begin(Wire);

  USBSerial.println("[7] WiFi Initialization...");
  WiFi.mode(WIFI_STA);
  WiFi.begin(ssid, password);
  
  USBSerial.println("[8] Initializing LVGL...");
  lv_init();
  lv_tick_set_cb(millis_cb);

  screenWidth = gfx->width();
  screenHeight = gfx->height();
  bufSize = (screenHeight * screenWidth) / 10; 
  disp_draw_buf = (lv_color_t *)heap_caps_malloc(bufSize * sizeof(lv_color_t), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  
  if (disp_draw_buf) {
    disp = lv_display_create(screenWidth, screenHeight);
    lv_display_set_flush_cb(disp, my_disp_flush);
    lv_display_set_buffers(disp, disp_draw_buf, NULL, bufSize * sizeof(lv_color_t), LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, my_touchpad_read);
    lv_display_add_event_cb(disp, rounder_event_cb, LV_EVENT_INVALIDATE_AREA, NULL);

    USBSerial.println("[9] Building UI Screens...");
    build_clock_screen();
    build_screen_2();
    build_screen_3();
    build_screen_4();
    lv_screen_load(screen_clock);
  }

  configTzTime(tzVancouver, ntpServer);
  USBSerial.println("--- SETUP COMPLETE ---");
}

void loop() {
  lv_timer_handler(); 
  uint32_t currentMillis = millis();
  
  if (currentMillis - lastMillis > 1000) {
    lastMillis = currentMillis;
    updateWifiIcon();
    struct tm timeinfo;
    if (WiFi.status() == WL_CONNECTED && getLocalTime(&timeinfo)) {
        updateClockHands(timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec, timeinfo.tm_mday);
    } else {
      RTC_DateTime datetime = rtc.getDateTime();
      updateClockHands(datetime.getHour(), datetime.getMinute(), datetime.getSecond(), datetime.getDay());
    }
  }
  delay(5);
}