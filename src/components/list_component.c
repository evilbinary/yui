#include "list_component.h"
#include "button_component.h"
#include "../backend.h"
#include "../event.h"
#include "../layer_update.h"
#include "../layout.h"
#include "../render.h"
#include "../util.h"
#include <stdio.h>
#include <stdlib.h>
/* YiYiYa: 列表按键诊断打印开关（0=默认静默） */
#define YUI_LIST_DIAG 0
#include <string.h>

#define LIST_DEFAULT_PADDING 4

static int list_get_padding(const Layer* layer, int index) {
    if (!layer || index < 0 || index > 3) {
        return LIST_DEFAULT_PADDING;
    }
    int configured = 0;
    for (int i = 0; i < 4; i++) {
        if (layer_padding_get(layer, i) != 0) {
            configured = 1;
            break;
        }
    }
    if (!configured) {
        return LIST_DEFAULT_PADDING;
    }
    return layer_padding_get(layer, index);
}

static int list_get_spacing(ListComponent* component) {
    Layer* layer = component->layer;
    if (layer && layer->layout_manager && layer->layout_manager->spacing > 0) {
        return layer->layout_manager->spacing;
    }
    return component->spacing;
}

static void list_sync_item_metrics(ListComponent* component) {
    if (!component || !component->layer) return;

    Layer* layer = component->layer;
    if (layer->item_template && layer->item_template->rect.h > 0) {
        component->item_height = layer->item_template->rect.h;
    }
    if (layer->layout_manager && layer->layout_manager->spacing > 0) {
        component->spacing = layer->layout_manager->spacing;
    }
}

static char* list_json_value_to_string(cJSON* item) {
    if (!item) return strdup("");
    if (cJSON_IsString(item)) {
        return strdup(item->valuestring ? item->valuestring : "");
    }
    if (cJSON_IsNumber(item)) {
        char buf[64];
        if (is_cjson_float(item)) {
            snprintf(buf, sizeof(buf), "%f", item->valuedouble);
        } else {
            snprintf(buf, sizeof(buf), "%d", item->valueint);
        }
        return strdup(buf);
    }
    if (cJSON_IsTrue(item)) return strdup("true");
    if (cJSON_IsFalse(item)) return strdup("false");
    if (cJSON_IsNull(item)) return strdup("");
    char* printed = cJSON_PrintUnformatted(item);
    return printed ? printed : strdup("");
}

static char* list_resolve_template(ListComponent* component, int index, const char* template_text) {
    Layer* layer = component->layer;
    if (!template_text || !template_text[0]) return strdup("");
    if (!layer || !layer->item_template) return strdup(template_text);
    if (!layer->data || !layer->data->json || !strstr(template_text, "${")) {
        return strdup(template_text);
    }

    cJSON* item = cJSON_GetArrayItem(layer->data->json, index);
    if (!item) return strdup(template_text);

    char* result = strdup(template_text);
    if (!result) return NULL;

    for (cJSON* field = item->child; field; field = field->next) {
        if (!field->string) continue;

        char placeholder[256];
        snprintf(placeholder, sizeof(placeholder), "${%s}", field->string);

        char* value = list_json_value_to_string(field);
        if (!value) continue;

        char* replaced = replace_placeholder(result, placeholder, value);
        free(value);
        if (replaced) {
            free(result);
            result = replaced;
        }
    }

    return result;
}

static Layer* list_resolve_font_layer(Layer* list_layer, Layer* template_layer) {
    if (template_layer && template_layer->font && template_layer->font->default_font) {
        return template_layer;
    }
    return list_layer;
}

static Color list_resolve_text_color(Layer* list_layer, Layer* template_layer) {
    Color text_color = template_layer ? template_layer->color : (Color){0, 0, 0, 0};
    if (text_color.a == 0 && list_layer) {
        text_color = list_layer->color;
    }
    if (text_color.a == 0) {
        text_color = (Color){229, 229, 234, 255};
    }
    return text_color;
}

static void list_fit_texture(Rect* item_rect, int* draw_w, int* draw_h, int avail_w, int avail_h) {
    if (*draw_w <= avail_w && *draw_h <= avail_h) return;
    if (avail_w < 1) avail_w = 1;
    if (avail_h < 1) avail_h = 1;

    float ratio = (float)(*draw_w) / (*draw_h);
    if ((*draw_w) * avail_h > avail_w * (*draw_h)) {
        *draw_w = avail_w;
        *draw_h = (int)(avail_w / ratio);
    } else {
        *draw_h = avail_h;
        *draw_w = (int)(avail_h * ratio);
    }
    if (*draw_w < 1) *draw_w = 1;
    if (*draw_h < 1) *draw_h = 1;
    (void)item_rect;
}

/* 文字保持原始字号，超出区域裁剪，不缩放（与 Text 组件一致） */
static void list_clip_texture_size(int* draw_w, int* draw_h, int* src_w, int* src_h,
                                   int avail_w, int avail_h, float density) {
    int visible_w = *draw_w;
    int visible_h = *draw_h;
    if (visible_w > avail_w) visible_w = avail_w;
    if (visible_h > avail_h) visible_h = avail_h;
    if (visible_w < 1) visible_w = 1;
    if (visible_h < 1) visible_h = 1;

    *src_w = (int)(visible_w * density + 0.5f);
    *src_h = (int)(visible_h * density + 0.5f);
    if (*src_w < 1) *src_w = 1;
    if (*src_h < 1) *src_h = 1;
    *draw_w = visible_w;
    *draw_h = visible_h;
}

static void list_get_item_rect(ListComponent* component, int index, Rect* out) {
    Layer* layer = component->layer;
    int spacing = list_get_spacing(component);
    int padding_top = list_get_padding(layer, 0);
    int padding_left = list_get_padding(layer, 3);
    int padding_right = list_get_padding(layer, 1);

    out->x = layer->rect.x + padding_left;
    out->y = layer->rect.y + padding_top +
             index * (component->item_height + spacing) - layer->scroll_offset;
    out->w = layer->rect.w - padding_left - padding_right;
    if (out->w < 0) out->w = 0;
    out->h = component->item_height;
}

static int list_point_in_item(ListComponent* component, int x, int y, int* out_index) {
    if (!component || !component->layer) return 0;

    Layer* layer = component->layer;
    if (x < layer->rect.x || x >= layer->rect.x + layer->rect.w ||
        y < layer->rect.y || y >= layer->rect.y + layer->rect.h) {
        return 0;
    }

    int count = list_component_get_item_count(component);
    for (int i = 0; i < count; i++) {
        Rect item_rect;
        list_get_item_rect(component, i, &item_rect);
        if (x >= item_rect.x && x < item_rect.x + item_rect.w &&
            y >= item_rect.y && y < item_rect.y + item_rect.h) {
            if (out_index) *out_index = i;
            return 1;
        }
    }
    return 0;
}

static void list_dispatch_select(ListComponent* component, int index) {
    Layer* layer = component->layer;
    if (!layer || component->on_select_name[0] == '\0') return;
    if (!layer->data || !layer->data->json) return;

    EventHandler handler = find_event_by_name(component->on_select_name);
    if (!handler) return;

    cJSON* item = cJSON_GetArrayItem(layer->data->json, index);
    if (!item) return;

    char* item_json = cJSON_PrintUnformatted(item);
    if (!item_json) return;

    if (!layer->event) {
        layer->event = calloc(1, sizeof(Event));
    }
    if (layer->event) {
        strncpy(layer->event->click_name,component->on_select_name,sizeof(layer->event->click_name) - 1);
        layer->event->click_name[sizeof(layer->event->click_name) - 1] = '\0';
    }

    if (layer->text) free(layer->text);
    layer->text = item_json;
    handler(layer);
}

static int list_data_update(Layer* layer, cJSON* data) {
    if (!layer || !layer->component || !data || !cJSON_IsArray(data)) return 0;

    ListComponent* component = (ListComponent*)layer->component;
    list_sync_item_metrics(component);

    int already_owned = layer->data && layer->data->json == data;
    if (!already_owned) {
        if (layer->data) {
            if (layer->data->json) cJSON_Delete(layer->data->json);
            free(layer->data);
            layer->data = NULL;
        }

        layer->data = (Data*)malloc(sizeof(Data));
        if (!layer->data) return 0;

        layer->data->json = data;
    }

    layer->data->size = cJSON_GetArraySize(data);
    component->hovered_index = -1;
    component->pressed_index = -1;

    list_component_update_content_size(component);
    mark_layer_dirty(layer, DIRTY_LAYOUT | DIRTY_TEXT);
    return already_owned ? 0 : 1;
}

static void list_layer_destroy(Layer* layer) {
    if (!layer || !layer->component) return;
    list_component_destroy((ListComponent*)layer->component);
    layer->component = NULL;
}

ListComponent* list_component_create(Layer* layer) {
    ListComponent* component = (ListComponent*)calloc(1, sizeof(ListComponent));
    if (!component) return NULL;

    component->layer = layer;
    component->item_height = 32;
    component->spacing = 4;
    component->hovered_index = -1;
    component->pressed_index = -1;
    component->focused_index = -1;

    layer->component = component;
    layer->render = list_component_render;
    layer->handle_pointer_event = list_component_handle_pointer_event;
    layer->handle_scroll_event = list_component_handle_scroll_event;
    layer->handle_key_event = list_component_handle_key_event;
    layer->focusable = 1;
    layer->on_data_update = list_data_update;
    layer->on_destroy = list_layer_destroy;

    return component;
}

void list_component_destroy(ListComponent* component) {
    if (!component) return;
    free(component);
}

ListComponent* list_component_create_from_json(Layer* layer, cJSON* json_obj) {
    ListComponent* component = list_component_create(layer);
    if (!component) return NULL;

    if (json_obj) {
        cJSON* item_height = cJSON_GetObjectItem(json_obj, "itemHeight");
        if (item_height && cJSON_IsNumber(item_height)) {
            component->item_height = item_height->valueint;
        }

        cJSON* events = cJSON_GetObjectItem(json_obj, "events");
        if (events) {
            cJSON* on_select = cJSON_GetObjectItem(events, "onSelect");
            if (on_select && cJSON_IsString(on_select) && on_select->valuestring) {
                const char* handler_name = on_select->valuestring;
                if (handler_name[0] == '@') handler_name++;
                strncpy(component->on_select_name, handler_name,
                        sizeof(component->on_select_name) - 1);
                component->on_select_name[sizeof(component->on_select_name) - 1] = '\0';
            }
        }
    }

    list_sync_item_metrics(component);
    list_component_update_content_size(component);
    return component;
}

void list_component_update_content_size(ListComponent* component) {
    if (!component || !component->layer) return;

    Layer* layer = component->layer;
    int count = list_component_get_item_count(component);
    int spacing = list_get_spacing(component);
    int padding_top = list_get_padding(layer, 0);
    int padding_bottom = list_get_padding(layer, 2);

    if (count > 0) {
        layer->content_height = padding_top + padding_bottom +
                                count * component->item_height +
                                (count - 1) * spacing;
    } else {
        layer->content_height = padding_top + padding_bottom;
    }
    layer->content_width = layer->rect.w;
}

int list_component_get_item_count(ListComponent* component) {
    if (!component || !component->layer || !component->layer->data) return 0;
    return component->layer->data->size;
}

int list_component_index_at_y(ListComponent* component, int x, int y) {
    int index = -1;
    if (list_point_in_item(component, x, y, &index)) {
        return index;
    }
    return -1;
}

static void list_render_item(ListComponent* component, int index, int is_hovered, int is_pressed) {
    Layer* layer = component->layer;
    Layer* template_layer = layer->item_template;
    if (!template_layer) return;

    Rect item_rect;
    list_get_item_rect(component, index, &item_rect);

    int visible_top = layer->rect.y;
    int visible_bottom = layer->rect.y + layer->rect.h;
    if (item_rect.y + item_rect.h < visible_top || item_rect.y > visible_bottom) {
        return;
    }

    Color bg_color = template_layer->bg_color;
    Color text_color = list_resolve_text_color(layer, template_layer);
    int radius = template_layer->radius;

    if (is_pressed) {
        if (template_layer->bg_color.a > 0) {
            bg_color.r = (unsigned char)(bg_color.r * 0.85f);
            bg_color.g = (unsigned char)(bg_color.g * 0.85f);
            bg_color.b = (unsigned char)(bg_color.b * 0.85f);
        } else {
            bg_color = (Color){128, 128, 128, 50};
        }
    } else if (is_hovered) {
        if (template_layer->bg_color.a > 0) {
            bg_color.r = (unsigned char)(bg_color.r * 0.92f + 255 * 0.08f);
            bg_color.g = (unsigned char)(bg_color.g * 0.92f + 255 * 0.08f);
            bg_color.b = (unsigned char)(bg_color.b * 0.92f + 255 * 0.08f);
        } else {
            bg_color = (Color){128, 128, 128, 30};
        }
    }

    if (bg_color.a > 0) {
        if (radius > 0) {
            backend_render_rounded_rect(&item_rect, bg_color, radius);
        } else {
            backend_render_fill_rect(&item_rect, bg_color);
        }
    }

    ButtonComponent* btn_template = NULL;
    if (template_layer->type == BUTTON && template_layer->component) {
        btn_template = (ButtonComponent*)template_layer->component;
    }

    Layer* font_layer = list_resolve_font_layer(layer, template_layer);
    if (font_layer && font_layer->font && !font_layer->font->default_font) {
        load_all_fonts(font_layer);
    }

    int content_x = item_rect.x + 10;
    int text_y_center = item_rect.y + item_rect.h / 2;
    int text_x_offset = 0;

    if (btn_template && btn_template->icon_text && btn_template->icon_text[0]) {
        char* icon_text = list_resolve_template(component, index, btn_template->icon_text);
        if (icon_text && icon_text[0]) {
            Texture* icon_tex = render_text(font_layer, icon_text, text_color);
            if (icon_tex) {
                int iw, ih;
                backend_query_texture(icon_tex, NULL, NULL, &iw, &ih);
                int icon_max = btn_template->icon_size > 0 ? btn_template->icon_size : 18;
                int icon_w = iw / (int)yui_density;
                int icon_h = ih / (int)yui_density;
                list_fit_texture(&item_rect, &icon_w, &icon_h, icon_max, icon_max);
                int icon_y = text_y_center - icon_h / 2;
                Rect icon_dst = {content_x, icon_y, icon_w, icon_h};
                backend_render_text_copy(icon_tex, NULL, &icon_dst);
                backend_render_text_destroy(icon_tex);
                text_x_offset = icon_w + 8;
            }
        }
        if (icon_text) free(icon_text);
    }

    const char* text_template = layer_get_text(template_layer);
    char* item_text = list_resolve_template(component, index, text_template);
    if (item_text && item_text[0]) {
        Texture* text_tex = render_text(font_layer, item_text, text_color);
        if (text_tex) {
            int tw, th;
            backend_query_texture(text_tex, NULL, NULL, &tw, &th);
            int draw_w = tw / (int)yui_density;
            int draw_h = th / (int)yui_density;
            int avail_w = item_rect.w - text_x_offset - 14;
            int avail_h = item_rect.h - 8;
            int src_w = tw;
            int src_h = th;
            list_clip_texture_size(&draw_w, &draw_h, &src_w, &src_h, avail_w, avail_h, yui_density);
            int text_x = content_x + text_x_offset;
            int text_y = text_y_center - draw_h / 2;
            Rect src = {0, 0, src_w, src_h};
            Rect dst = {text_x, text_y, draw_w, draw_h};
            backend_render_text_copy(text_tex, &src, &dst);
            backend_render_text_destroy(text_tex);
        }
    }
    if (item_text) free(item_text);
}

void list_component_render(Layer* layer) {
    if (!layer || !layer->component) return;

    ListComponent* component = (ListComponent*)layer->component;
    list_sync_item_metrics(component);
    list_component_update_content_size(component);

    if (layer->bg_color.a > 0) {
        if (layer->radius > 0) {
            backend_render_rounded_rect(&layer->rect, layer->bg_color, layer->radius);
        } else {
            backend_render_fill_rect(&layer->rect, layer->bg_color);
        }
    }

    int padding_top = list_get_padding(layer, 0);
    int padding_right = list_get_padding(layer, 1);
    int padding_bottom = list_get_padding(layer, 2);
    int padding_left = list_get_padding(layer, 3);
    Rect content_rect = {
        layer->rect.x + padding_left,
        layer->rect.y + padding_top,
        layer->rect.w - padding_left - padding_right,
        layer->rect.h - padding_top - padding_bottom
    };
    if (content_rect.w < 1 || content_rect.h < 1) {
        return;
    }
    Rect prev_clip;
    if (!render_clip_push(&content_rect, &prev_clip)) {
        return;
    }

    int count = list_component_get_item_count(component);
    int focused = (layer->state & LAYER_STATE_FOCUSED) ? 1 : 0;
    int active = -1;
    if (focused) {
        if (component->focused_index < 0 && count > 0) {
            component->focused_index = 0;
        }
        if (component->focused_index >= count) {
            component->focused_index = count > 0 ? count - 1 : -1;
        }
        /* 有键盘焦点时只显示键盘焦点项，避免鼠标 hover 造成两个高亮 */
        active = component->focused_index;
    } else {
        active = component->hovered_index;
    }
    for (int i = 0; i < count; i++) {
        list_render_item(component, i, i == active,
                         component->pressed_index == i);
    }

    render_clip_pop(&prev_clip);
}

static int list_can_vertical_pan(const Layer* layer);

/* 鼠标 hover：若列表已聚焦，同步键盘焦点项，避免出现两个高亮 */
static void list_set_hover(ListComponent* component, int index) {
    Layer* layer;
    if (!component) return;
    component->hovered_index = index;
    layer = component->layer;
    if (layer && (layer->state & LAYER_STATE_FOCUSED) && index >= 0 &&
        component->focused_index != index) {
        component->focused_index = index;
        mark_layer_dirty(layer, DIRTY_COLOR | DIRTY_TEXT);
    }
}

int list_component_handle_pointer_event(Layer* layer, PointerEvent* event) {
    if (!layer || !event || !layer->component) return 0;

    ListComponent* component = (ListComponent*)layer->component;
    int index = -1;
    int inside = list_point_in_item(component, event->x, event->y, &index);
    int can_pan = list_can_vertical_pan(layer);
    int in_layer = event->x >= layer->rect.x && event->x < layer->rect.x + layer->rect.w &&
                   event->y >= layer->rect.y && event->y < layer->rect.y + layer->rect.h;
    int tracking = component->pressed_index >= 0 || component->touch_scrolled;

    /* 未在列表内且无进行中的手势时不吞事件，否则上方工具栏按钮会被 can_pan 抢走 */
    if (!in_layer && !tracking) {
        return 0;
    }

    /* 鼠标滚轮：List 不是 View/Grid，默认滚动处理不会接管，这里自行滚动 */
    if (event->phase == POINTER_WHEEL) {
        if (!in_layer) {
            return 0;
        }
        list_component_handle_scroll_event(layer, event->delta_y);
        return 1;
    }

    if (event->phase == POINTER_MOVE) {
        if (event->device == POINTER_DEVICE_TOUCH && event->finger_count > 1) {
            list_set_hover(component, inside ? index : -1);
            return inside || can_pan || tracking;
        }
        int adx = event->delta_x < 0 ? -event->delta_x : event->delta_x;
        int ady = event->delta_y < 0 ? -event->delta_y : event->delta_y;
        if (ady >= adx && (adx >= 2 || ady >= 2)) {
            if (layout_scroll_vertical(layer, event->delta_y)) {
                component->touch_scrolled = 1;
                pointer_gesture_mark_scrolled();
                component->pressed_index = -1;
                return 1;
            }
        }

        list_set_hover(component, inside ? index : -1);
        if (!inside || component->pressed_index < 0) {
            if (!inside) component->pressed_index = -1;
        }
        return inside || can_pan || tracking;
    }

    if (event->device == POINTER_DEVICE_MOUSE && event->button != SDL_BUTTON_LEFT) {
        return inside;
    }

    if (event->phase == POINTER_DOWN) {
        if (!in_layer) {
            return 0;
        }
        component->touch_scrolled = 0;
        component->pressed_index = inside ? index : -1;
        list_set_hover(component, inside ? index : -1);
        return 1;
    }

    if (event->phase == POINTER_CANCEL) {
        component->pressed_index = -1;
        component->touch_scrolled = 0;
        return tracking ? 1 : 0;
    }

    if (event->phase == POINTER_UP) {
        int clicked = inside && component->pressed_index == index && index >= 0;
        int was_tracking = tracking;
        component->pressed_index = -1;
        component->touch_scrolled = 0;
        if (clicked) {
            list_dispatch_select(component, index);
        }
        return inside || clicked || was_tracking;
    }

    return inside;
}

void list_component_handle_scroll_event(Layer* layer, int scroll_delta) {
    if (!layer || !layer->component || scroll_delta == 0) return;

    list_component_update_content_size((ListComponent*)layer->component);
    layout_scroll_vertical(layer, -scroll_delta * 20);
}

static int list_can_vertical_pan(const Layer* layer) {
    if (!layer) return 0;

    int padding_top = list_get_padding(layer, 0);
    int padding_bottom = list_get_padding(layer, 2);
    return layer->content_height > layer->rect.h - padding_top - padding_bottom;
}

/* 把聚焦项滚动到可见区域 */
static void list_ensure_index_visible(ListComponent* component, int index) {
    Layer* layer = component->layer;
    Rect item_rect;
    int top;
    int bottom;
    if (!layer || index < 0) return;

    list_component_update_content_size(component);
    list_get_item_rect(component, index, &item_rect);

    top = layer->rect.y + list_get_padding(layer, 0);
    bottom = layer->rect.y + layer->rect.h - list_get_padding(layer, 2);
    /* layout_scroll_vertical 的 delta 为“内容下移量”：正数使内容下移（显示上方），
     * 负数使内容上移（显示下方），与 scroll_offset 反向。 */
    if (item_rect.y < top) {
        layout_scroll_vertical(layer, top - item_rect.y);
    } else if (item_rect.y + item_rect.h > bottom) {
        layout_scroll_vertical(layer, -((item_rect.y + item_rect.h) - bottom));
    }
}

int list_component_handle_key_event(Layer* layer, KeyEvent* event) {
    if (!layer || !event || !layer->component) return 0;

    /* YiYiYa: 诊断——列表收到键盘事件的时刻（与 SDL 侧的 t= 同一个毫秒钟），
       用它减去 "YIYIYA pump key=… t=" 就是"xwin事件→SDL→列表"这跳的延迟。 */
    if (event->type == KEY_EVENT_DOWN) {
        if (YUI_LIST_DIAG) printf("YUI: list key=%d t=%u\n", (int)event->data.key.key_code,
               (unsigned)backend_get_ticks());
    }

    ListComponent* component = (ListComponent*)layer->component;
    if (event->type != KEY_EVENT_DOWN) return 0;

    int count = list_component_get_item_count(component);
    if (count <= 0) return 0;

    switch (event->data.key.key_code) {
        case SDLK_UP: {
            int next = component->focused_index <= 0 ? 0 : component->focused_index - 1;
            /* 已在首项：不消费，让焦点移到列表上方 */
            if (component->focused_index <= 0 && layer->scroll_offset <= 0) return 0;
            component->focused_index = next;
            list_ensure_index_visible(component, next);
            mark_layer_dirty(layer, DIRTY_COLOR | DIRTY_TEXT);
            return 1;
        }
        case SDLK_DOWN: {
            int last = count - 1;
            int next = component->focused_index < 0 ? 0 : component->focused_index + 1;
            /* 末项：保持焦点不丢失（消费按键但不移动） */
            if (next > last) {
                return 1;
            }
            component->focused_index = next;
            list_ensure_index_visible(component, next);
            mark_layer_dirty(layer, DIRTY_COLOR | DIRTY_TEXT);
            return 1;
        }
        case SDLK_RETURN:
        case SDLK_SPACE: {
            int index = component->focused_index >= 0
                            ? component->focused_index
                            : component->hovered_index;
            if (index >= 0) {
                list_dispatch_select(component, index);
                return 1;
            }
            return 0;
        }
        default:
            return 0;
    }
}
