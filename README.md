# esp-wifi-setup

`components/wifi_setup`: Wi-Fi station with a setup hotspot for ESP-IDF
(5.3 or later; tested with v5.5.5 on ESP32-S3).

- The network is kept by the Wi-Fi driver in the default `nvs` partition, so
  other firmware that keeps it there (with `nvs` at the same offset and size)
  shares it.
- With no network saved, when the saved one is not joined within 30 s, when
  BOOT is held for 3 s, or on `wifi_setup_open()`, the device opens an open
  hotspot named after its address, e.g. `Radio 10.10.X.Y`, next to its
  station, so the name says what to type in the browser.
- The address is 10.10.X.Y/24 by default, X.Y from the end of the device's
  MAC, so two devices, or a home network on the same /24, are unlikely to
  meet. `hotspot_ip` sets the address (and with it the /24), and
  `hotspot_mac_octets` how many of its last octets come from the MAC: 0
  (the address as given), 1 (only the last octet) or 2 (the last two, 10.10.X.Y,
  the default). Without `hotspot_ip` the base address is `{ 10, 10, 0, 1 }`.
- On the hotspot, any name and any address leads to the setup page:
  - DNS: every name is answered with the device's address, whichever DNS
    server the guest asks (one fixed in the phone included).
  - TCP, UDP and ping to any address other than the device's are redirected
    to the device, and its replies carry the address the guest used. So
    http://1.2.3.4/ opens the page, a ping to anywhere is answered, and https
    is refused at once (no listener on 443), unless the https option is on.
  - Inside the hotspot's subnet the device answers ARP for every address,
    so those addresses are caught the same way.
  - Left alone: the device's own address, broadcast, multicast and loopback
    addresses, IP fragments, and the guests' own addresses (learned from
    DHCP leases, ARP and their traffic), so guests still reach each other.
    ARP probes without a sender address get no answer, so a guest checking
    its new address finds it free.
  - Up to 48 flows are remembered; the least recently used one makes room.
  - Phones' internet checks over http get "yes", so no login sheet pops up
    and the page stays in a normal browser.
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
cfg.hotspot_name = "Radio";            /* hotspot "Radio 10.10.X.Y" */
cfg.title = "Radio setup";
ESP_ERROR_CHECK(wifi_setup_start(&cfg));
wifi_setup_wait_ip(portMAX_DELAY);
```

Extra fields on the page (`wifi_setup_field_t`) have a key, a label and
`get`/`set` callbacks; `examples/basic` adds a device name.
`include/wifi_setup.h` documents every option: timing, the BOOT GPIO
(`-1` for none), a fallback network for builds that ship with one.

## https (option)

`CONFIG_WIFI_SETUP_HTTPS` (menuconfig, "Wi-Fi setup") also serves the page on
port 443. On first use each device makes its own EC P-256 key and a
self-signed certificate for its hotspot address, valid until 2055, and keeps
them in NVS (namespace `wifi_setup`). Browsers still warn about a self-signed
certificate, and sites that insist on https (HSTS) cannot be opened through
the hotspot at all, so this only helps someone who types `https://` and the
device's address. It costs about 40 KB of RAM per https connection while the
hotspot is open, and flash for the TLS server. Off by default.

## Licence

MIT.
