// SPDX-License-Identifier: Apache-2.0
// Gea host platform umbrella — device + host services ONLY.
//
// Deliberately excludes the UI engine (ui/document.h) and the reactive layer
// (ui/signal.h). Host package .cpp include THIS, so @geastack/host carries no
// transitive dependency on engine/reactive. The full framework umbrella
// (gea/embedded.h) is this + ui/document.h + ui/signal.h, for engine/app code.

#pragma once

#include <display.h>
#include "host/backends.h"
#include "host/css.h"
#include "host/dom_rect.h"
#include "host/form_controls.h"
#include "host/fetch.h"
#include "geolocation.h"
#include "host/websocket.h"
#include "host/http.h"
#include "host/media.h"
#include "host/rtc.h"
#include "host/touch.h"
#include "host/apps.h"
#include "host/image.h"
#include "host/tile_loader.h"
#include "host/memory.h"
#include "host/simd.h"
#include "host/input.h"
#include "host/buttons.h"
#include "host/gpio.h"
#include "host/uart.h"
#include "host/device_io.h"
#include "host/lora.h"
#include "host/esp_now.h"
#include "host/ieee802154.h"
#include "host/usb_drive.h"
#include "host/bluetooth_speaker.h"
#include "host/magnetometer.h"
#include "host/clock.h"
#include "host/profiler.h"
#include "host/storage.h"
#include "host/battery.h"
#include "host/background.h"
#include "host/crypto.h"
#include "host/opus.h"
#include "host/files.h"
#include "host/menu.h"
#include "host/system.h"
#include "host/speaker_embedding.h"
#include "host/menu_bar.h"
#include "host/notify.h"
#include "host/phone_link.h"
#include "host/local_notifications.h"
#include "host/notification_relay.h"
#include "host/device_control.h"
#include <input.h>
#include "host/audio.h"
#include "host/video.h"
#include "host/display.h"
#include "host/navigator.h"
#include "host/camera.h"
#include "host/timers.h"
#include "host/window.h"
