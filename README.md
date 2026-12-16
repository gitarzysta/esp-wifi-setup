# esp-wifi-setup

`components/wifi_setup`: Wi-Fi station with a setup hotspot for ESP-IDF
(5.3 or later; tested with v5.5.5 on ESP32-S3).

- The network is kept by the Wi-Fi driver in the default `nvs` partition, so
  other firmware that keeps it there (with `nvs` at the same offset and size)
  shares it.
- With no network saved, when the saved one is not joined within 30 s, when
  BOOT is held for 3 s, or on `wifi_setup_open()`, the device opens an open
  hotspot `<prefix>-XXXXXX` next to its station.
- On the hotspot, any address in a browser leads to the setup page. A DNS
  server answers every name with the device, and phones' internet checks get
  "yes", so no login sheet pops up and the page stays in a normal browser.
  The page lists the networks around, joins the one picked while the hotspot
  stays up, and shows the device's new address, or why the network did not
  take (wrong password, not found). In that case the network saved before is
  put back. The application can add its own fields to the page.
- The hotspot closes 60 s after the device joined. Its DNS and web server
  exist only while it is open.

## Adding it to a project

In the project's `main/idf_component.yml`:

```yaml
dependencies:
  wifi_setup:
    git: https://github.com/gitarzysta/esp-wifi-setup.git
    path: components/wifi_setup
    version: main        # or a tag or commit
```

and `REQUIRES wifi_setup` in the component that uses it.

## Using it

```c
#include "nvs_flash.h"
#include "wifi_setup.h"

ESP_ERROR_CHECK(nvs_flash_init());
wifi_setup_config_t cfg = WIFI_SETUP_CONFIG_DEFAULT();
cfg.hotspot_prefix = "radio";          /* hotspot "radio-A1B2C3" */
cfg.title = "Radio setup";
ESP_ERROR_CHECK(wifi_setup_start(&cfg));
wifi_setup_wait_ip(portMAX_DELAY);
```

Extra fields on the page (`wifi_setup_field_t`) have a key, a label and
`get`/`set` callbacks; `examples/basic` adds a device name.
`include/wifi_setup.h` documents every option: timing, the BOOT GPIO
(`-1` for none), a fallback network for builds that ship with one.

## Licence

MIT.
