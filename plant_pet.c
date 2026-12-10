#include <furi.h>
#include <furi_hal.h>
#include <furi_hal_rtc.h>
#include <gui/gui.h>
#include <gui/canvas.h>
#include <gui/view_port.h>
#include <input/input.h>
#include <notification/notification.h>
#include <notification/notification_messages.h>
#include <storage/storage.h>
#include "plant_pet_icons.h"

/* Support both naming conventions from icon asset compiler */
#ifndef I_plant_seed_32x32
#define I_plant_seed_32x32 I_plant_seed
#endif
#ifndef I_plant_sprout_32x32
#define I_plant_sprout_32x32 I_plant_sprout
#endif
#ifndef I_plant_leafy_32x32
#define I_plant_leafy_32x32 I_plant_leafy
#endif
#ifndef I_plant_bloom_32x32
#define I_plant_bloom_32x32 I_plant_bloom
#endif
#ifndef I_plant_wilted_32x32
#define I_plant_wilted_32x32 I_plant_wilted
#endif

#define PLANT_PET_SAVE_MAGIC         0x504C4E54U /* 'PLNT' */
#define PLANT_PET_SAVE_VERSION       2U
#define PLANT_PET_DATA_DIR           "/ext/apps_data/plant_pet"
#define PLANT_PET_SAVE_PATH          "/ext/apps_data/plant_pet/save.bin"
#define PLANT_PET_TIMER_TICK_MS      50U

/* 40 minutes per 1% decay = 1.5% per hour = 36% per 24 hours */
#define PLANT_PET_DECAY_INTERVAL_SEC 2400U
#define PLANT_PET_WATER_THRESHOLD    70U
#define PLANT_PET_WATER_ADD_PERCENT  35U

typedef enum {
    PlantStageSeed = 0,
    PlantStageSprout,
    PlantStageLeafy,
    PlantStageBloom,
    PlantStageWilted,
} PlantStage;

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint8_t version;
    uint8_t hydration;
    uint16_t reserved;
    uint32_t waters_count;
    uint32_t streak_days;
    uint32_t last_watered_ts;
    uint32_t last_streak_day_ts;
    uint32_t last_decay_ts;
} PlantPetSave;

typedef enum {
    AppEventTypeInput,
    AppEventTypeTick,
} AppEventType;

typedef struct {
    AppEventType type;
    InputEvent input;
} AppEvent;

typedef struct {
    PlantPetSave save_data;
    bool show_info;
    uint8_t anim_droplets_tick;
    uint8_t anim_pot_bounce;
    uint8_t water_toast_ticks;
    uint8_t already_watered_toast_ticks;
    uint8_t last_water_added;
    uint32_t last_tick_ts;

    Gui* gui;
    ViewPort* view_port;
    FuriMessageQueue* event_queue;
    FuriMutex* model_mutex;
    FuriTimer* timer;
    NotificationApp* notifications;
} PlantPetApp;

static PlantStage plant_pet_get_stage(const PlantPetSave* save) {
    if(save->hydration <= 15) {
        return PlantStageWilted;
    }
    if(save->waters_count < 3) {
        return PlantStageSeed;
    } else if(save->waters_count < 8) {
        return PlantStageSprout;
    } else if(save->waters_count < 15) {
        return PlantStageLeafy;
    } else {
        return PlantStageBloom;
    }
}

static bool plant_pet_can_water(const PlantPetSave* save) {
    return (save->hydration < PLANT_PET_WATER_THRESHOLD);
}

static void plant_pet_apply_decay(PlantPetSave* save, uint32_t current_ts) {
    if(save->last_decay_ts == 0) {
        save->last_decay_ts = current_ts;
    }
    if(save->last_watered_ts == 0) {
        save->last_watered_ts = current_ts;
        save->last_streak_day_ts = current_ts;
    }

    if(current_ts > save->last_decay_ts) {
        uint32_t elapsed_sec = current_ts - save->last_decay_ts;
        uint32_t decay_steps = elapsed_sec / PLANT_PET_DECAY_INTERVAL_SEC;

        if(decay_steps > 0) {
            if(save->hydration > decay_steps) {
                save->hydration -= (uint8_t)decay_steps;
            } else {
                save->hydration = 0;
            }
            save->last_decay_ts += decay_steps * PLANT_PET_DECAY_INTERVAL_SEC;
        }
    }

    /* Missing more than 48 hours without watering resets streak to 0 */
    if(save->last_watered_ts > 0 && current_ts > save->last_watered_ts) {
        if((current_ts - save->last_watered_ts) > (48U * 3600U)) {
            save->streak_days = 0;
        }
    }
}

static void plant_pet_water(PlantPetApp* app, uint32_t current_ts) {
    PlantPetSave* save = &app->save_data;

    uint8_t old_hydration = save->hydration;
    if(save->hydration + PLANT_PET_WATER_ADD_PERCENT > 100U) {
        save->hydration = 100U;
    } else {
        save->hydration += PLANT_PET_WATER_ADD_PERCENT;
    }
    app->last_water_added = save->hydration - old_hydration;
    save->waters_count++;

    /* Daily streak logic: consecutive calendar days advance streak */
    uint32_t current_day = current_ts / 86400U;
    if(save->streak_days == 0 || save->last_streak_day_ts == 0) {
        save->streak_days = 1;
        save->last_streak_day_ts = current_ts;
    } else {
        uint32_t last_streak_day = save->last_streak_day_ts / 86400U;

        if(current_day == last_streak_day + 1U) {
            save->streak_days++;
            save->last_streak_day_ts = current_ts;
        } else if(current_day > last_streak_day + 1U) {
            save->streak_days = 1;
            save->last_streak_day_ts = current_ts;
        }
        /* If current_day == last_streak_day: already counted for today */
    }

    save->last_watered_ts = current_ts;
    save->last_decay_ts = current_ts;
    app->anim_droplets_tick = 12;
    app->anim_pot_bounce = 6;
    app->water_toast_ticks = 20;

    notification_message(app->notifications, &sequence_success);
}

static void plant_pet_replant(PlantPetApp* app, uint32_t current_ts) {
    PlantPetSave* save = &app->save_data;
    save->magic = PLANT_PET_SAVE_MAGIC;
    save->version = PLANT_PET_SAVE_VERSION;
    save->hydration = 80;
    save->reserved = 0;
    save->waters_count = 0;
    save->streak_days = 1;
    save->last_watered_ts = current_ts;
    save->last_streak_day_ts = current_ts;
    save->last_decay_ts = current_ts;

    app->anim_droplets_tick = 12;
    app->anim_pot_bounce = 6;
    app->water_toast_ticks = 20;

    notification_message(app->notifications, &sequence_success);
}

static bool plant_pet_save_to_file(const PlantPetSave* save) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    (void)storage_simply_mkdir(storage, PLANT_PET_DATA_DIR);

    File* file = storage_file_alloc(storage);
    bool success = false;
    if(storage_file_open(file, PLANT_PET_SAVE_PATH, FSAM_WRITE, FSOM_CREATE_ALWAYS)) {
        size_t written = storage_file_write(file, save, sizeof(PlantPetSave));
        success = (written == sizeof(PlantPetSave));
    }
    storage_file_close(file);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);
    return success;
}

static bool plant_pet_load_from_file(PlantPetSave* save) {
    Storage* storage = furi_record_open(RECORD_STORAGE);
    File* file = storage_file_alloc(storage);
    bool loaded = false;

    if(storage_file_open(file, PLANT_PET_SAVE_PATH, FSAM_READ, FSOM_OPEN_EXISTING)) {
        size_t read_bytes = storage_file_read(file, save, sizeof(PlantPetSave));
        if(read_bytes >= 24 && save->magic == PLANT_PET_SAVE_MAGIC) {
            loaded = true;
            if(read_bytes < sizeof(PlantPetSave) || save->last_decay_ts == 0) {
                save->last_decay_ts = save->last_watered_ts;
                save->version = PLANT_PET_SAVE_VERSION;
            }
        }
    }
    storage_file_close(file);
    storage_file_free(file);
    furi_record_close(RECORD_STORAGE);

    if(!loaded) {
        save->magic = PLANT_PET_SAVE_MAGIC;
        save->version = PLANT_PET_SAVE_VERSION;
        save->hydration = 80;
        save->reserved = 0;
        save->waters_count = 0;
        save->streak_days = 0;
        save->last_watered_ts = 0;
        save->last_streak_day_ts = 0;
        save->last_decay_ts = 0;
    }
    return loaded;
}

static void plant_pet_draw_callback(Canvas* canvas, void* context) {
    furi_assert(canvas);
    furi_assert(context);
    PlantPetApp* app = context;

    furi_mutex_acquire(app->model_mutex, FuriWaitForever);

    const PlantPetSave* save = &app->save_data;
    PlantStage stage = plant_pet_get_stage(save);
    uint32_t now = furi_hal_rtc_get_timestamp();

    canvas_clear(canvas);
    canvas_set_color(canvas, ColorBlack);

    /* --- Top Header & Streak Badge --- */
    canvas_set_font(canvas, FontSecondary);
    const char* stage_str = "Seed";
    switch(stage) {
    case PlantStageSeed:
        stage_str = "Stage: Seed";
        break;
    case PlantStageSprout:
        stage_str = "Stage: Sprout";
        break;
    case PlantStageLeafy:
        stage_str = "Stage: Leafy";
        break;
    case PlantStageBloom:
        stage_str = "Stage: Blooming";
        break;
    case PlantStageWilted:
        stage_str = "! WILTED !";
        break;
    }
    canvas_draw_str(canvas, 2, 10, stage_str);

    char streak_buf[24];
    snprintf(
        streak_buf, sizeof(streak_buf), "Streak: %lud", (unsigned long)save->streak_days);
    canvas_draw_str_aligned(canvas, 126, 10, AlignRight, AlignBottom, streak_buf);

    canvas_draw_line(canvas, 0, 12, 127, 12);

    /* --- Plant & Pot Sprite (32x32 1-bit monochrome PNG sprite) --- */
    int32_t pot_offset_y = 0;
    if(app->anim_pot_bounce > 2) {
        pot_offset_y = 2;
    } else if(app->anim_pot_bounce > 0) {
        pot_offset_y = 1;
    }

    int32_t plant_x = 38;
    int32_t plant_y = 17 + pot_offset_y;

    const Icon* plant_icon = NULL;
    switch(stage) {
    case PlantStageSeed:
        plant_icon = &I_plant_seed_32x32;
        break;
    case PlantStageSprout:
        plant_icon = &I_plant_sprout_32x32;
        break;
    case PlantStageLeafy:
        plant_icon = &I_plant_leafy_32x32;
        break;
    case PlantStageBloom:
        plant_icon = &I_plant_bloom_32x32;
        break;
    case PlantStageWilted:
        plant_icon = &I_plant_wilted_32x32;
        break;
    }

    if(plant_icon) {
        canvas_draw_icon(canvas, plant_x, plant_y, plant_icon);
    }

    /* --- Animated Water Droplets falling into pot soil --- */
    if(app->anim_droplets_tick > 0) {
        int32_t step = 12 - (int32_t)app->anim_droplets_tick;
        int32_t dy = 14 + step * 2;
        int32_t soil_y = plant_y + 18;
        if(dy < soil_y) {
            canvas_draw_line(canvas, plant_x + 10, dy, plant_x + 10, dy + 2);
            canvas_draw_dot(canvas, plant_x + 9, dy + 2);
            canvas_draw_dot(canvas, plant_x + 11, dy + 2);

            if(dy - 4 >= 14) {
                canvas_draw_line(canvas, plant_x + 16, dy - 4, plant_x + 16, dy - 2);
                canvas_draw_dot(canvas, plant_x + 15, dy - 2);
                canvas_draw_dot(canvas, plant_x + 17, dy - 2);
            }

            if(dy - 8 >= 14) {
                canvas_draw_line(canvas, plant_x + 22, dy - 8, plant_x + 22, dy - 6);
                canvas_draw_dot(canvas, plant_x + 21, dy - 6);
                canvas_draw_dot(canvas, plant_x + 23, dy - 6);
            }
        } else {
            /* Splash on soil */
            canvas_draw_dot(canvas, plant_x + 11, soil_y - 1);
            canvas_draw_dot(canvas, plant_x + 16, soil_y - 2);
            canvas_draw_dot(canvas, plant_x + 21, soil_y - 1);
        }
    }

    /* --- Toast notification "+XX%" --- */
    if(app->water_toast_ticks > 0) {
        int32_t toast_y = 28 - (20 - (int32_t)app->water_toast_ticks) / 2;
        canvas_set_font(canvas, FontSecondary);
        char toast_buf[16];
        snprintf(
            toast_buf,
            sizeof(toast_buf),
            "+%u%%",
            (unsigned int)(app->last_water_added ? app->last_water_added : PLANT_PET_WATER_ADD_PERCENT));
        canvas_draw_str(canvas, 74, toast_y, toast_buf);
    }

    /* --- Cannot Water Reminder Toast (when H2O >= 70%) --- */
    if(app->already_watered_toast_ticks > 0) {
        canvas_set_font(canvas, FontSecondary);
        canvas_set_color(canvas, ColorWhite);
        canvas_draw_rbox(canvas, 14, 18, 80, 13, 2);
        canvas_set_color(canvas, ColorBlack);
        canvas_draw_rframe(canvas, 14, 18, 80, 13, 2);
        canvas_draw_str_aligned(canvas, 54, 27, AlignCenter, AlignBottom, "Need H2O < 70%!");
    }

    /* --- Vertical Hydration Bar & HUD --- */
    canvas_set_font(canvas, FontSecondary);
    canvas_draw_str(canvas, 107, 22, "H2O");
    canvas_draw_rframe(canvas, 110, 24, 12, 28, 1);

    uint8_t fill = (save->hydration * 24U) / 100U;
    if(fill > 24U) fill = 24U;
    if(fill > 0) {
        canvas_draw_box(canvas, 112, 24 + 26 - fill, 8, fill);
    }

    char percent_buf[16];
    snprintf(
        percent_buf,
        sizeof(percent_buf),
        "%lu%%",
        (unsigned long)save->hydration);
    canvas_draw_str_aligned(canvas, 116, 62, AlignCenter, AlignBottom, percent_buf);

    /* --- Bottom Controls Prompt --- */
    if(stage == PlantStageWilted) {
        canvas_draw_str(canvas, 2, 62, "[OK] Replant");
    } else if(!plant_pet_can_water(save)) {
        canvas_draw_str(canvas, 2, 62, "Not thirsty    [Up] Info");
    } else {
        canvas_draw_str(canvas, 2, 62, "[OK] Water    [Up] Info");
    }

    /* --- Info Overlay --- */
    if(app->show_info) {
        canvas_set_color(canvas, ColorWhite);
        canvas_draw_rbox(canvas, 10, 14, 108, 47, 3);
        canvas_set_color(canvas, ColorBlack);
        canvas_draw_rframe(canvas, 10, 14, 108, 47, 3);

        canvas_set_font(canvas, FontPrimary);
        canvas_draw_str_aligned(canvas, 64, 24, AlignCenter, AlignBottom, "Plant Pet Info");

        canvas_set_font(canvas, FontSecondary);
        uint32_t hours_since = 0;
        if(now > save->last_watered_ts && save->last_watered_ts > 0) {
            hours_since = (now - save->last_watered_ts) / 3600U;
        }

        char info_line[36];
        snprintf(
            info_line,
            sizeof(info_line),
            "Watered: %luh ago",
            (unsigned long)hours_since);
        canvas_draw_str(canvas, 14, 34, info_line);

        snprintf(
            info_line,
            sizeof(info_line),
            "Total Waters: %lu",
            (unsigned long)save->waters_count);
        canvas_draw_str(canvas, 14, 44, info_line);

        bool can_water = plant_pet_can_water(save);
        snprintf(
            info_line,
            sizeof(info_line),
            "Status: %s",
            can_water ? "Thirsty (<70%)" : "Full (>=70%)");
        canvas_draw_str(canvas, 14, 54, info_line);
    }

    furi_mutex_release(app->model_mutex);
}

static void plant_pet_input_callback(InputEvent* input_event, void* context) {
    furi_assert(context);
    FuriMessageQueue* event_queue = context;
    AppEvent event;
    event.type = AppEventTypeInput;
    event.input = *input_event;
    furi_message_queue_put(event_queue, &event, FuriWaitForever);
}

static void plant_pet_timer_callback(void* context) {
    furi_assert(context);
    FuriMessageQueue* event_queue = context;
    AppEvent event;
    memset(&event, 0, sizeof(event));
    event.type = AppEventTypeTick;
    furi_message_queue_put(event_queue, &event, 0);
}

static PlantPetApp* plant_pet_app_alloc(void) {
    PlantPetApp* app = malloc(sizeof(PlantPetApp));
    furi_assert(app);
    memset(app, 0, sizeof(PlantPetApp));

    plant_pet_load_from_file(&app->save_data);

    uint32_t now = furi_hal_rtc_get_timestamp();
    if(app->save_data.last_decay_ts == 0) {
        app->save_data.last_decay_ts = now;
    }
    if(app->save_data.last_watered_ts == 0) {
        app->save_data.last_watered_ts = now;
        app->save_data.last_streak_day_ts = now;
    }

    plant_pet_apply_decay(&app->save_data, now);
    app->last_tick_ts = now;

    app->model_mutex = furi_mutex_alloc(FuriMutexTypeNormal);
    app->event_queue = furi_message_queue_alloc(8, sizeof(AppEvent));

    app->view_port = view_port_alloc();
    view_port_draw_callback_set(app->view_port, plant_pet_draw_callback, app);
    view_port_input_callback_set(app->view_port, plant_pet_input_callback, app->event_queue);

    app->gui = furi_record_open(RECORD_GUI);
    gui_add_view_port(app->gui, app->view_port, GuiLayerFullscreen);

    app->notifications = furi_record_open(RECORD_NOTIFICATION);

    app->timer = furi_timer_alloc(plant_pet_timer_callback, FuriTimerTypePeriodic, app->event_queue);
    furi_timer_start(app->timer, furi_ms_to_ticks(PLANT_PET_TIMER_TICK_MS));

    return app;
}

static void plant_pet_app_free(PlantPetApp* app) {
    furi_assert(app);

    furi_timer_stop(app->timer);
    furi_timer_free(app->timer);

    gui_remove_view_port(app->gui, app->view_port);
    view_port_free(app->view_port);
    furi_record_close(RECORD_GUI);

    furi_record_close(RECORD_NOTIFICATION);

    furi_message_queue_free(app->event_queue);
    furi_mutex_free(app->model_mutex);

    free(app);
}

int32_t plant_pet_app(void* p) {
    UNUSED(p);

    PlantPetApp* app = plant_pet_app_alloc();

    bool running = true;
    AppEvent event;

    while(running) {
        FuriStatus status = furi_message_queue_get(app->event_queue, &event, FuriWaitForever);
        if(status != FuriStatusOk) {
            continue;
        }

        uint32_t now = furi_hal_rtc_get_timestamp();

        if(event.type == AppEventTypeInput) {
            if(event.input.type == InputTypeShort) {
                switch(event.input.key) {
                case InputKeyBack:
                    if(app->show_info) {
                        furi_mutex_acquire(app->model_mutex, FuriWaitForever);
                        app->show_info = false;
                        furi_mutex_release(app->model_mutex);
                    } else {
                        running = false;
                    }
                    break;

                case InputKeyUp:
                case InputKeyDown:
                case InputKeyRight:
                    furi_mutex_acquire(app->model_mutex, FuriWaitForever);
                    app->show_info = !app->show_info;
                    furi_mutex_release(app->model_mutex);
                    break;

                case InputKeyLeft:
                    furi_mutex_acquire(app->model_mutex, FuriWaitForever);
                    if(plant_pet_get_stage(&app->save_data) == PlantStageWilted) {
                        plant_pet_replant(app, now);
                    } else {
                        app->show_info = !app->show_info;
                    }
                    furi_mutex_release(app->model_mutex);
                    break;

                case InputKeyOk:
                    furi_mutex_acquire(app->model_mutex, FuriWaitForever);
                    if(plant_pet_get_stage(&app->save_data) == PlantStageWilted) {
                        plant_pet_replant(app, now);
                    } else if(plant_pet_can_water(&app->save_data)) {
                        plant_pet_water(app, now);
                    } else {
                        /* H2O is still >= 70%: show reminder and gentle haptic tick */
                        app->already_watered_toast_ticks = 25;
                        notification_message(app->notifications, &sequence_single_vibro);
                    }
                    furi_mutex_release(app->model_mutex);
                    break;

                default:
                    break;
                }
            } else if(event.input.type == InputTypeLong) {
                if(event.input.key == InputKeyLeft) {
                    /* Long-press Left allows replanting/resetting anytime */
                    furi_mutex_acquire(app->model_mutex, FuriWaitForever);
                    plant_pet_replant(app, now);
                    furi_mutex_release(app->model_mutex);
                }
            }
            view_port_update(app->view_port);
        } else if(event.type == AppEventTypeTick) {
            furi_mutex_acquire(app->model_mutex, FuriWaitForever);

            if(app->anim_droplets_tick > 0) {
                app->anim_droplets_tick--;
            }
            if(app->anim_pot_bounce > 0) {
                app->anim_pot_bounce--;
            }
            if(app->water_toast_ticks > 0) {
                app->water_toast_ticks--;
            }
            if(app->already_watered_toast_ticks > 0) {
                app->already_watered_toast_ticks--;
            }

            if(now - app->last_tick_ts >= 60U) {
                plant_pet_apply_decay(&app->save_data, now);
                app->last_tick_ts = now;
            }

            furi_mutex_release(app->model_mutex);
            view_port_update(app->view_port);
        }
    }

    /* Save persistent state to SD card before exiting */
    plant_pet_save_to_file(&app->save_data);

    /* Clean exit with zero memory leaks */
    plant_pet_app_free(app);

    return 0;
}
