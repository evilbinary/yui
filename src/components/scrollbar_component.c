#include "scrollbar_component.h"
#include "../render.h"
#include "../backend.h"
#include "../util.h"
#include "../layer.h"
#include "../layer_update.h"
#include <stdlib.h>
#include <string.h>

extern Layer* g_ui_root;

// 前向声明parse_color函数
extern void parse_color(char* color_string, Color* color);

static void scrollbar_resolve_target(ScrollbarComponent* component) {
    if (!component) {
        return;
    }
    if (component->target_id[0] && g_ui_root) {
        Layer* resolved = find_layer_by_id(g_ui_root, component->target_id);
        if (resolved) {
            component->target_layer = resolved;
        }
    }
}

static int scrollbar_clamp_int(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

/* Content extent relative to target's top-left.  Works for both absolute-layout
 * children (after layout) and relative coordinates (during creation). */
static int scrollbar_content_extent(Layer* target, int vertical) {
    int extent = 0;
    int i;
    if (!target) return 0;
    if (target->content_height > 0 && vertical) {
        extent = target->content_height;
    }
    if (target->content_width > 0 && !vertical) {
        extent = target->content_width;
    }
    if (target->children) {
        for (i = 0; i < target->child_count; i++) {
            Layer* child = target->children[i];
            if (!child) continue;
            if (vertical) {
                int bottom = child->rect.y + child->rect.h;
                int rel = bottom >= target->rect.y ? bottom - target->rect.y : bottom;
                if (rel > extent) extent = rel;
            } else {
                int right = child->rect.x + child->rect.w;
                int rel = right >= target->rect.x ? right - target->rect.x : right;
                if (rel > extent) extent = rel;
            }
        }
    }
    return extent;
}

static void scrollbar_layer_destroy(Layer* layer) {
    if (!layer || !layer->component) {
        return;
    }
    scrollbar_component_destroy((ScrollbarComponent*)layer->component);
    layer->component = NULL;
}

// 创建滚动条组件
ScrollbarComponent* scrollbar_component_create(Layer* layer, Layer* target_layer, ScrollbarDirection direction) {
    if (!layer) {
        return NULL;
    }
    
    ScrollbarComponent* component = (ScrollbarComponent*)malloc(sizeof(ScrollbarComponent));
    if (!component) {
        return NULL;
    }
    
    memset(component, 0, sizeof(ScrollbarComponent));
    component->layer = layer;
    component->target_layer = target_layer;
    component->direction = direction;
    component->thickness = 8;  // 默认厚度
    component->track_color = (Color){200, 200, 200, 255};  // 默认轨道颜色
    component->thumb_color = (Color){100, 100, 100, 255};  // 默认滑块颜色
    component->is_dragging = 0;
    component->drag_offset = 0;
    component->visible = 1;
    component->target_id[0] = '\0';
    
    // 组件内部创建滑块图层
    component->thumb_rect.x = 0;
    component->thumb_rect.y = 0;
    component->thumb_rect.w = 20; // 默认宽度
    component->thumb_rect.h = 20; // 默认高度
    
    // 设置组件指针和自定义渲染函数
    layer->component = component;
    layer->render = scrollbar_component_render;
    
    // 绑定事件处理函数
    layer->handle_pointer_event = scrollbar_component_handle_pointer_event;
    layer->on_destroy = scrollbar_layer_destroy;
    // 初始更新位置
    scrollbar_component_update_position(component);
    
    return component;
}

// 更新滚动条位置和大小
void scrollbar_component_update_position(ScrollbarComponent* component) {
    // 全面的参数检查
    if (!component || !component->layer) {
        return;
    }
    scrollbar_resolve_target(component);
    Layer* target = component->target_layer;
    Layer* scrollbar_layer = component->layer;
    if (!target) {
        return;
    }

    /* 没有显式尺寸时保持旧行为：自动停靠到目标右侧/底部。 */
    int explicit_rect = scrollbar_layer->rect.w > 0 && scrollbar_layer->rect.h > 0;
    int thickness = component->thickness > 0 ? component->thickness : 8;

    if (component->direction == SCROLLBAR_DIRECTION_VERTICAL) {
        int visible_height = target->rect.h;
        if (visible_height < 1) visible_height = 1;
        int content_height = scrollbar_content_extent(target, 1);
        if (content_height <= visible_height) {
            scrollbar_component_set_visible(component, 0);
            return;
        }
        scrollbar_component_set_visible(component, 1);

        if (!explicit_rect) {
            scrollbar_layer->rect.x = target->rect.x + target->rect.w - thickness;
            scrollbar_layer->rect.y = target->rect.y;
            scrollbar_layer->rect.w = thickness;
            scrollbar_layer->rect.h = target->rect.h;
        } else if (scrollbar_layer->rect.x == 0 && scrollbar_layer->rect.y == 0) {
            scrollbar_layer->rect.x = target->rect.x + target->rect.w - scrollbar_layer->rect.w;
            scrollbar_layer->rect.y = target->rect.y;
        }

        int track_h = scrollbar_layer->rect.h;
        if (track_h < 1) track_h = 1;
        int max_thumb = track_h;
        int thumb_h = (int)((float)track_h * (float)visible_height /
                            (float)content_height);
        int min_thumb = track_h < 24 ? track_h : 24;
        if (thumb_h < min_thumb) thumb_h = min_thumb;
        if (thumb_h > max_thumb) thumb_h = max_thumb;
        int max_scroll = content_height - visible_height;
        int thumb_y = 0;
        if (max_scroll > 0 && track_h > thumb_h) {
            thumb_y = (int)((float)scrollbar_clamp_int(target->scroll_offset, 0, max_scroll) /
                            (float)max_scroll * (float)(track_h - thumb_h));
        }
        component->thumb_rect.x = 0;
        component->thumb_rect.y = thumb_y;
        component->thumb_rect.w = scrollbar_layer->rect.w;
        component->thumb_rect.h = thumb_h;
    } else {
        int visible_width = target->rect.w;
        if (visible_width < 1) visible_width = 1;
        int content_width = scrollbar_content_extent(target, 0);
        if (content_width <= visible_width) {
            scrollbar_component_set_visible(component, 0);
            return;
        }
        scrollbar_component_set_visible(component, 1);

        if (!explicit_rect) {
            scrollbar_layer->rect.x = target->rect.x;
            scrollbar_layer->rect.y = target->rect.y + target->rect.h - thickness;
            scrollbar_layer->rect.w = target->rect.w;
            scrollbar_layer->rect.h = thickness;
        } else if (scrollbar_layer->rect.x == 0 && scrollbar_layer->rect.y == 0) {
            scrollbar_layer->rect.x = target->rect.x;
            scrollbar_layer->rect.y = target->rect.y + target->rect.h - scrollbar_layer->rect.h;
        }

        int track_w = scrollbar_layer->rect.w;
        if (track_w < 1) track_w = 1;
        int thumb_w = (int)((float)track_w * (float)visible_width /
                            (float)content_width);
        int min_thumb = track_w < 24 ? track_w : 24;
        if (thumb_w < min_thumb) thumb_w = min_thumb;
        if (thumb_w > track_w) thumb_w = track_w;
        int max_scroll = content_width - visible_width;
        int thumb_x = 0;
        if (max_scroll > 0 && track_w > thumb_w) {
            thumb_x = (int)((float)scrollbar_clamp_int(target->scroll_offset_x, 0, max_scroll) /
                            (float)max_scroll * (float)(track_w - thumb_w));
        }
        component->thumb_rect.x = thumb_x;
        component->thumb_rect.y = 0;
        component->thumb_rect.w = thumb_w;
        component->thumb_rect.h = scrollbar_layer->rect.h;
    }
}

// 处理鼠标事件
int scrollbar_component_handle_pointer_event(Layer* layer, PointerEvent* event) {
    ScrollbarComponent* component = (ScrollbarComponent*)layer->component;
    if (!component) {
        return 0;
    }
    scrollbar_resolve_target(component);
    Layer* target = component->target_layer;
    if (!target) {
        return 0;
    }
    scrollbar_component_update_position(component);

    Rect absolute_thumb_rect = component->thumb_rect;
    absolute_thumb_rect.x += layer->rect.x;
    absolute_thumb_rect.y += layer->rect.y;

    if (event->phase == POINTER_DOWN && event->button == BUTTON_LEFT) {
        Point pt = {event->x, event->y};
        if (point_in_rect(pt, absolute_thumb_rect)) {
            component->is_dragging = 1;
            if (component->direction == SCROLLBAR_DIRECTION_VERTICAL) {
                component->drag_offset = event->y - absolute_thumb_rect.y;
            } else {
                component->drag_offset = event->x - absolute_thumb_rect.x;
            }
            return 1;
        }
    } else if (event->phase == POINTER_UP) {
        if (component->is_dragging) {
            component->is_dragging = 0;
            return 1;
        }
        return 0;
    }

    if (component->is_dragging) {
        if (component->direction == SCROLLBAR_DIRECTION_VERTICAL) {
            int visible_height = target->rect.h > 0 ? target->rect.h : 1;
            int content_height = scrollbar_content_extent(target, 1);
            int new_y = event->y - component->drag_offset - layer->rect.y;
            int max_y = layer->rect.h - component->thumb_rect.h;
            if (max_y < 1) max_y = 1;
            new_y = scrollbar_clamp_int(new_y, 0, max_y);
            int max_scroll = content_height - visible_height;
            if (max_scroll < 0) max_scroll = 0;
            target->scroll_offset = (int)((float)new_y / (float)max_y *
                                          (float)max_scroll);
            target->scroll_offset = scrollbar_clamp_int(target->scroll_offset,
                                                        0, max_scroll);
        } else {
            int visible_width = target->rect.w > 0 ? target->rect.w : 1;
            int content_width = scrollbar_content_extent(target, 0);
            int new_x = event->x - component->drag_offset - layer->rect.x;
            int max_x = layer->rect.w - component->thumb_rect.w;
            if (max_x < 1) max_x = 1;
            new_x = scrollbar_clamp_int(new_x, 0, max_x);
            int max_scroll = content_width - visible_width;
            if (max_scroll < 0) max_scroll = 0;
            target->scroll_offset_x = (int)((float)new_x / (float)max_x *
                                            (float)max_scroll);
            target->scroll_offset_x = scrollbar_clamp_int(target->scroll_offset_x,
                                                          0, max_scroll);
        }
        mark_layer_dirty(target, DIRTY_LAYOUT | DIRTY_CHILDREN);
        mark_layer_dirty(layer, DIRTY_COLOR);
        scrollbar_component_update_position(component);
        return 1;
    }
    return 0;
}

// 渲染滚动条
void scrollbar_component_render(Layer* layer) {
    ScrollbarComponent* component = (ScrollbarComponent*)layer->component;
    if (!component) {
        return;
    }
    scrollbar_component_update_position(component);
    if (!component->visible) {
        return;
    }
    int radius = component->direction == SCROLLBAR_DIRECTION_VERTICAL
                     ? layer->rect.w / 2
                     : layer->rect.h / 2;
    if (radius > 8) radius = 8;

    Rect track_rect = layer->rect;
    backend_render_rounded_rect(&track_rect, component->track_color, radius);

    Rect thumb_rect = component->thumb_rect;
    thumb_rect.x += layer->rect.x;
    thumb_rect.y += layer->rect.y;
    backend_render_rounded_rect(&thumb_rect, component->thumb_color, radius);
}


void* scrollbar_component_create_from_json_adapter(Layer* layer, cJSON* json_obj)
{
    Layer* target = layer && layer->parent ? layer->parent : layer;
    if (!layer || !layer->parent) {
        printf("Warning: SCROLLBAR layer %s has no parent layer\n",
               layer && layer->id[0] ? layer->id : "<unknown>");
    }
    return scrollbar_component_create_from_json(layer, target, json_obj);
}

// 从JSON创建滚动条组件
ScrollbarComponent* scrollbar_component_create_from_json(Layer* layer,Layer* target_layer, cJSON* json_obj) {
    if (!layer || !json_obj) {
        return NULL;
    }

    // 获取滚动方向
    ScrollbarDirection direction = SCROLLBAR_DIRECTION_VERTICAL;
    cJSON* direction_json = cJSON_GetObjectItem(json_obj, "direction");
    if (direction_json && cJSON_IsString(direction_json)) {
        if (strcmp(direction_json->valuestring, "horizontal") == 0) {
            direction = SCROLLBAR_DIRECTION_HORIZONTAL;
        }
    }

    // 创建滚动条组件
    ScrollbarComponent* component = scrollbar_component_create(layer, target_layer, direction);
    if (!component) {
        return NULL;
    }

    cJSON* target_json = cJSON_GetObjectItem(json_obj, "target");
    if (target_json && cJSON_IsString(target_json) && target_json->valuestring) {
        strncpy(component->target_id, target_json->valuestring,
                sizeof(component->target_id) - 1);
        component->target_id[sizeof(component->target_id) - 1] = '\0';
        scrollbar_resolve_target(component);
    }

    // 设置厚度
    cJSON* thickness_json = cJSON_GetObjectItem(json_obj, "thickness");
    if (thickness_json && cJSON_IsNumber(thickness_json)) {
        scrollbar_component_set_thickness(component, thickness_json->valueint);
    }
    
    // 兼容旧的 scrollbarWidth 属性
    cJSON* scrollbar_width_json = cJSON_GetObjectItem(json_obj, "scrollbarWidth");
    if (scrollbar_width_json && cJSON_IsNumber(scrollbar_width_json)) {
        scrollbar_component_set_thickness(component, scrollbar_width_json->valueint);
    }

    // 设置轨道颜色
    cJSON* track_color_json = cJSON_GetObjectItem(json_obj, "trackColor");
    if (track_color_json && cJSON_IsString(track_color_json)) {
        Color track_color;
        parse_color(track_color_json->valuestring, &track_color);
        scrollbar_component_set_colors(component, track_color, component->thumb_color);
    }

    // 设置滑块颜色
    cJSON* thumb_color_json = cJSON_GetObjectItem(json_obj, "thumbColor");
    if (thumb_color_json && cJSON_IsString(thumb_color_json)) {
        Color thumb_color;
        parse_color(thumb_color_json->valuestring, &thumb_color);
        scrollbar_component_set_colors(component, component->track_color, thumb_color);
    }

    // 设置可见性
    cJSON* visible_json = cJSON_GetObjectItem(json_obj, "visible");
    if (visible_json && cJSON_IsBool(visible_json)) {
        scrollbar_component_set_visible(component, cJSON_IsTrue(visible_json) ? 1 : 0);
    }

    return component;
}

// 设置滚动条厚度
void scrollbar_component_set_thickness(ScrollbarComponent* component, int thickness) {
    if (!component) {
        return;
    }
    component->thickness = thickness;
    scrollbar_component_update_position(component);
}

// 设置滚动条颜色
void scrollbar_component_set_colors(ScrollbarComponent* component, Color track_color, Color thumb_color) {
    if (!component) {
        return;
    }
    component->track_color = track_color;
    component->thumb_color = thumb_color;
}

// 设置滚动条可见性
void scrollbar_component_set_visible(ScrollbarComponent* component, int visible) {
    if (!component) {
        return;
    }
    component->visible = visible;
}

// 销毁滚动条组件
void scrollbar_component_destroy(ScrollbarComponent* component) {
    if (!component) return;
    
    // 清理指针
    component->layer = NULL;
    component->target_layer = NULL;
    
    free(component);
}