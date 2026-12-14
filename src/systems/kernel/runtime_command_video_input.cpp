#include "fortify/systems/kernel/runtime_command_video_input.h"

#include "fortify/systems/kernel/kernel_string.h"
#include "fortify/systems/console/console.h"
#include "fortify/systems/serial/serial.h"
#include "fortify/systems/video/renderer.h"
#include "fortify/systems/video/cursor.h"
#include "fortify/systems/subsystems/subsystems.h"

bool kernel_handle_video_input_runtime_command(const char *command, bool *runtime_keyboard_events_to_commands) {
    if (command == 0) {
        return false;
    }
    if (kernel_string_equals(command, "cursor-validate")) {
        const uint64_t packets = input_mouse_packet_total();
        const uint64_t moves = cursor_move_total();
        const bool parity = packets == moves;
        const bool hardware_ok = cursor_hardware_ready() &&
                                 cursor_hardware_on_readback();
        const bool pass = parity && hardware_ok && cursor_visible();
        char packets_hex[19];
        char moves_hex[19];
        char x_hex[19];
        char y_hex[19];
        kernel_format_hex64(packets_hex, packets);
        kernel_format_hex64(moves_hex, moves);
        kernel_format_hex64(x_hex, static_cast<uint64_t>(cursor_x()));
        kernel_format_hex64(y_hex, static_cast<uint64_t>(cursor_y()));
        serial_write(pass ?
                     "[INFO] cursor: validate=pass hardware=1 visible=1 packet/move=" :
                     "[WARN] cursor: validate=fail ");
        serial_write(packets_hex);
        serial_write("/");
        serial_write(moves_hex);
        serial_write(" pos=");
        serial_write(x_hex);
        serial_write("/");
        serial_write(y_hex);
        serial_write(" stage=");
        serial_write(cursor_transport_stage());
        serial_write("\n");
        console_write(pass ?
                      "[INFO] cursor: validate=pass hardware=1 visible=1 packet/move=" :
                      "[WARN] cursor: validate=fail ");
        console_write(packets_hex);
        console_write("/");
        console_write(moves_hex);
        console_write(" pos=");
        console_write(x_hex);
        console_write("/");
        console_write(y_hex);
        console_write(" stage=");
        console_write(cursor_transport_stage());
        console_write("\n");
        return true;
    }
    if (kernel_string_equals(command, "cursor-stats")) {
        char x_hex[19];
        char y_hex[19];
        char moves_hex[19];
        char updates_hex[19];
        kernel_format_hex64(x_hex, static_cast<uint64_t>(cursor_x()));
        kernel_format_hex64(y_hex, static_cast<uint64_t>(cursor_y()));
        kernel_format_hex64(moves_hex, cursor_move_total());
        kernel_format_hex64(updates_hex, cursor_update_total());
        char packets_hex[19];
        char fifo_start_hex[19];
        char fifo_size_hex[19];
        char fifo_min_hex[19];
        char fifo_max_hex[19];
        char fifo_next_hex[19];
        char fifo_stop_hex[19];
        char on_readback_hex[19];
        kernel_format_hex64(packets_hex, input_mouse_packet_total());
        kernel_format_hex64(fifo_start_hex, cursor_fifo_start());
        kernel_format_hex64(fifo_size_hex, cursor_fifo_size());
        kernel_format_hex64(fifo_min_hex, cursor_fifo_min());
        kernel_format_hex64(fifo_max_hex, cursor_fifo_max());
        kernel_format_hex64(fifo_next_hex, cursor_fifo_next());
        kernel_format_hex64(fifo_stop_hex, cursor_fifo_stop());
        kernel_format_hex64(on_readback_hex,
                            cursor_hardware_on_readback() ? 1 : 0);
        serial_write(cursor_hardware_ready() ?
                     "[INFO] cursor: active=vmware-svga " :
                     cursor_hardware_available() ?
                     "[INFO] cursor: active=software device=vmware-svga-detected " :
                     "[INFO] cursor: active=software device=none ");
        serial_write("visible=");
        serial_write(cursor_visible() ? "1 " : "0 ");
        serial_write("x=");
        serial_write(x_hex);
        serial_write(" y=");
        serial_write(y_hex);
        serial_write(" moves=");
        serial_write(moves_hex);
        serial_write(" updates=");
        serial_write(updates_hex);
        serial_write(" stage=");
        serial_write(cursor_transport_stage());
        serial_write(" packets=");
        serial_write(packets_hex);
        serial_write(" fifo(start/size/min/max)=");
        serial_write(fifo_start_hex);
        serial_write("/");
        serial_write(fifo_size_hex);
        serial_write("/");
        serial_write(fifo_min_hex);
        serial_write("/");
        serial_write(fifo_max_hex);
        serial_write(" next/stop=");
        serial_write(fifo_next_hex);
        serial_write("/");
        serial_write(fifo_stop_hex);
        serial_write(" on-readback=");
        serial_write(on_readback_hex);
        serial_write("\n");
        console_write(cursor_hardware_ready() ?
                      "[INFO] cursor: active=vmware-svga " :
                      cursor_hardware_available() ?
                      "[INFO] cursor: active=software device=vmware-svga-detected " :
                      "[INFO] cursor: active=software device=none ");
        console_write("visible=");
        console_write(cursor_visible() ? "1 " : "0 ");
        console_write("x=");
        console_write(x_hex);
        console_write(" y=");
        console_write(y_hex);
        console_write(" moves=");
        console_write(moves_hex);
        console_write(" updates=");
        console_write(updates_hex);
        console_write(" stage=");
        console_write(cursor_transport_stage());
        console_write(" packets=");
        console_write(packets_hex);
        console_write(" fifo(start/size/min/max)=");
        console_write(fifo_start_hex);
        console_write("/");
        console_write(fifo_size_hex);
        console_write("/");
        console_write(fifo_min_hex);
        console_write("/");
        console_write(fifo_max_hex);
        console_write(" next/stop=");
        console_write(fifo_next_hex);
        console_write("/");
        console_write(fifo_stop_hex);
        console_write(" on-readback=");
        console_write(on_readback_hex);
        console_write("\n");
        return true;
    }
    if (kernel_string_equals(command, "security-status")) {
        security_status status;
        status.tpm = false;
        status.secure_boot = false;
        status.network = false;
        status.overall_health = 0;
        if (!security_status_get(&status)) {
            serial_write("[WARN] security: status unavailable\n");
            console_write("[WARN] security: status unavailable\n");
            return true;
        }
        serial_write("[INFO] security: tpm=");
        serial_write(status.tpm ? "ready" : "missing");
        serial_write(" secure_boot=");
        serial_write(status.secure_boot ? "ready" : "off");
        serial_write(" network=");
        serial_write(status.network ? "ready" : "offline");
        serial_write(status.overall_health == 2 ? " health=green\n" :
                     status.overall_health == 1 ? " health=amber\n" : " health=red\n");
        console_write("[INFO] security: tpm=");
        console_write(status.tpm ? "ready" : "missing");
        console_write(" secure_boot=");
        console_write(status.secure_boot ? "ready" : "off");
        console_write(" network=");
        console_write(status.network ? "ready" : "offline");
        console_write(status.overall_health == 2 ? " health=green\n" :
                      status.overall_health == 1 ? " health=amber\n" : " health=red\n");
        return true;
    }
    if (kernel_string_equals(command, "renderer-stats")) {
        char fill_hex[19];
        char blit_hex[19];
        char pixels_hex[19];
        kernel_format_hex64(fill_hex, renderer_fill_operations());
        kernel_format_hex64(blit_hex, renderer_blit_operations());
        kernel_format_hex64(pixels_hex, renderer_pixels_processed());
        serial_write("[INFO] renderer: backend=software fill=");
        serial_write(fill_hex);
        serial_write(" blit=");
        serial_write(blit_hex);
        serial_write(" pixels=");
        serial_write(pixels_hex);
        serial_write("\n");
        console_write("[INFO] renderer: backend=software fill=");
        console_write(fill_hex);
        console_write(" blit=");
        console_write(blit_hex);
        console_write(" pixels=");
        console_write(pixels_hex);
        console_write("\n");
        return true;
    }
    if (kernel_string_equals(command, "video-demo")) {
        const bool enabled = video_demo_enabled();
        serial_write("[INFO] video: serial cmd video-demo current=");
        serial_write(enabled ? "1\n" : "0\n");
        console_write("[INFO] video: serial cmd video-demo current=");
        console_write(enabled ? "1\n" : "0\n");
        return true;
    }
    if (kernel_string_starts_with(command, "video-demo ")) {
        const char *value_text = command + 11;
        uint64_t enabled = 0;
        if (!kernel_parse_u64_decimal(value_text, &enabled) || enabled > 1) {
            serial_write("[WARN] video: serial cmd video-demo expects 0 or 1\n");
            console_write("[WARN] video: serial cmd video-demo expects 0 or 1\n");
            return true;
        }
        video_set_demo_enabled(enabled != 0);
        serial_write("[INFO] video: serial cmd video-demo set=");
        serial_write(enabled != 0 ? "1\n" : "0\n");
        console_write("[INFO] video: serial cmd video-demo set=");
        console_write(enabled != 0 ? "1\n" : "0\n");
        return true;
    }
    if (kernel_string_equals(command, "video-style")) {
        char style_hex[19];
        const uint64_t style = video_render_style();
        kernel_format_hex64(style_hex, style);
        serial_write("[INFO] video: serial cmd video-style current=");
        serial_write(style_hex);
        serial_write(" (0=solid,1=wire,2=both)\n");
        console_write("[INFO] video: serial cmd video-style current=");
        console_write(style_hex);
        console_write(" (0=solid,1=wire,2=both)\n");
        return true;
    }
    if (kernel_string_starts_with(command, "video-style ")) {
        const char *value_text = command + 12;
        uint64_t style = 0;
        if (!kernel_parse_u64_decimal(value_text, &style) || style > 2 || !video_set_render_style(style)) {
            serial_write("[WARN] video: serial cmd video-style expects 0..2\n");
            console_write("[WARN] video: serial cmd video-style expects 0..2\n");
            return true;
        }
        char style_hex[19];
        kernel_format_hex64(style_hex, style);
        serial_write("[INFO] video: serial cmd video-style set=");
        serial_write(style_hex);
        serial_write("\n");
        console_write("[INFO] video: serial cmd video-style set=");
        console_write(style_hex);
        console_write("\n");
        return true;
    }
    if (kernel_string_equals(command, "video-speed")) {
        char speed_hex[19];
        const uint64_t speed = video_spin_step();
        kernel_format_hex64(speed_hex, speed);
        serial_write("[INFO] video: serial cmd video-speed current=");
        serial_write(speed_hex);
        serial_write("\n");
        console_write("[INFO] video: serial cmd video-speed current=");
        console_write(speed_hex);
        console_write("\n");
        return true;
    }
    if (kernel_string_starts_with(command, "video-speed ")) {
        const char *value_text = command + 12;
        uint64_t speed = 0;
        if (!kernel_parse_u64_decimal(value_text, &speed) || !video_set_spin_step(speed)) {
            serial_write("[WARN] video: serial cmd video-speed expects 1..32\n");
            console_write("[WARN] video: serial cmd video-speed expects 1..32\n");
            return true;
        }
        char speed_hex[19];
        kernel_format_hex64(speed_hex, speed);
        serial_write("[INFO] video: serial cmd video-speed set=");
        serial_write(speed_hex);
        serial_write("\n");
        console_write("[INFO] video: serial cmd video-speed set=");
        console_write(speed_hex);
        console_write("\n");
        return true;
    }
    if (kernel_string_equals(command, "video-font")) {
        char style_hex[19];
        const uint64_t style = video_font_style();
        kernel_format_hex64(style_hex, style);
        serial_write("[INFO] video: serial cmd video-font current=");
        serial_write(style_hex);
        serial_write(" (0=mono,1=bold,2=shadow)\n");
        console_write("[INFO] video: serial cmd video-font current=");
        console_write(style_hex);
        console_write(" (0=mono,1=bold,2=shadow)\n");
        return true;
    }
    if (kernel_string_equals(command, "input-kbd")) {
        serial_write("[INFO] input: serial cmd input-kbd current=");
        serial_write(*runtime_keyboard_events_to_commands ? "1\n" : "0\n");
        console_write("[INFO] input: serial cmd input-kbd current=");
        console_write(*runtime_keyboard_events_to_commands ? "1\n" : "0\n");
        return true;
    }
    if (kernel_string_starts_with(command, "input-kbd ")) {
        const char *value_text = command + 10;
        uint64_t enabled = 0;
        if (!kernel_parse_u64_decimal(value_text, &enabled) || enabled > 1) {
            serial_write("[WARN] input: serial cmd input-kbd expects 0 or 1\n");
            console_write("[WARN] input: serial cmd input-kbd expects 0 or 1\n");
            return true;
        }
        *runtime_keyboard_events_to_commands = (enabled != 0);
        serial_write("[INFO] input: serial cmd input-kbd set=");
        serial_write(*runtime_keyboard_events_to_commands ? "1\n" : "0\n");
        console_write("[INFO] input: serial cmd input-kbd set=");
        console_write(*runtime_keyboard_events_to_commands ? "1\n" : "0\n");
        return true;
    }
    if (kernel_string_starts_with(command, "video-font ")) {
        const char *value_text = command + 11;
        uint64_t style = 0;
        if (!kernel_parse_u64_decimal(value_text, &style) || style > 2 || !video_set_font_style(style)) {
            serial_write("[WARN] video: serial cmd video-font expects 0..2\n");
            console_write("[WARN] video: serial cmd video-font expects 0..2\n");
            return true;
        }
        char style_hex[19];
        kernel_format_hex64(style_hex, style);
        serial_write("[INFO] video: serial cmd video-font set=");
        serial_write(style_hex);
        serial_write("\n");
        console_write("[INFO] video: serial cmd video-font set=");
        console_write(style_hex);
        console_write("\n");
        return true;
    }
    if (kernel_string_equals(command, "video-text-scale")) {
        char scale_hex[19];
        const uint64_t scale = video_text_scale();
        kernel_format_hex64(scale_hex, scale);
        serial_write("[INFO] video: serial cmd video-text-scale current=");
        serial_write(scale_hex);
        serial_write("\n");
        console_write("[INFO] video: serial cmd video-text-scale current=");
        console_write(scale_hex);
        console_write("\n");
        return true;
    }
    if (kernel_string_starts_with(command, "video-text-scale ")) {
        const char *value_text = command + 17;
        uint64_t scale = 0;
        if (!kernel_parse_u64_decimal(value_text, &scale) || !video_set_text_scale(scale)) {
            serial_write("[WARN] video: serial cmd video-text-scale expects 1..4\n");
            console_write("[WARN] video: serial cmd video-text-scale expects 1..4\n");
            return true;
        }
        char scale_hex[19];
        kernel_format_hex64(scale_hex, scale);
        serial_write("[INFO] video: serial cmd video-text-scale set=");
        serial_write(scale_hex);
        serial_write("\n");
        console_write("[INFO] video: serial cmd video-text-scale set=");
        console_write(scale_hex);
        console_write("\n");
        return true;
    }
    return false;
}
