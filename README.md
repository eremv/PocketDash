# PocketDash v0.7.5 for PocketBook 626

A standalone Ukrainian dashboard for firmware **U626.5.20.1157**. It runs as a native InkView application and contacts public feeds, Ariston NET, optional EcoFlow stations and local Tapo devices over Wi-Fi. The first launch uses landscape (1024 × 758). PocketDash remembers the last selected orientation, including portrait (758 × 1024). No home server is required.

## Before installing

Build from a source checkout with Docker, then copy the resulting package to the reader over USB. The target is the PocketBook 626. Operation on physical hardware and live service compatibility still need verification.

**Follow official air raid notifications.** The dashboard is a secondary display. An E Ink screen can retain an old image when asleep or switched off. The schedule describes planned times. Check the DTEK website for current service at your building.

## Build the device app

Use Docker Desktop on macOS or Docker Engine on Linux with Linux AMD64 container support. Start Docker and allow internet access for the initial Debian packages and PocketBook SDK download. The image uses the SDK 5.19 branch and SDK-A13 toolchain to target ARMv7 with the softfp ABI.

From the project root run the build script. It mounts the checkout at `/work` and replaces generated files in `dist/`.

```sh
sh tools/build-626.sh
```

The build creates `dist/PocketDash-626.zip`, containing `applications/PocketDash.app` and the `applications/pocketdash/` configuration and CA certificate directory. The Docker build copies current Debian CA roots. HTTPS peer and host verification remain enabled. The initial SDK download can be large.

Alternatively, on Linux with the [PocketBook SDK](https://github.com/pocketbook/SDK_6.3.0/tree/5.19) installed, make sure its compiler can run and that Make, Python 3 and Debian CA certificates are installed. Adjust the SDK path below.

```sh
make package SDK_ROOT=/absolute/path/to/SDK_6.3.0/SDK-A13
```

The ZIP packager includes only the executable, example configuration and CA roots. It excludes local API tokens, caches and test fixtures.

## Install or update

1. Close PocketDash and connect the reader by USB in storage mode. For updates, back up `applications/PocketDash.app` and `applications/pocketdash/` privately.
2. **Fresh install** — Extract `dist/PocketDash-626.zip` to a temporary folder. Merge its `applications/` folder into the root of internal storage. Check for `applications/PocketDash.app`, `applications/pocketdash/config.json` and `applications/pocketdash/cacert.pem`. Avoid nesting two `applications` folders.
3. **Update** — Copy the new executable and CA bundle to the paths above. Keep your existing configuration, preferences and account files.
4. Optionally [configure an outage address](#address-configuration). Safely eject, check the date and time, save a Wi-Fi network in system settings and launch PocketDash from Applications. Tap **Оновити** and inspect **Опції → Джерела**. Use the separate header button to check alerts.
5. To roll back, close the app and restore the backed-up files.

### Keep reader data private

Keep the entire reader data directory and profile backups out of Git and issue reports. They can contain addresses, network settings, saved accounts and cached responses. Enter device credentials on the reader. Check screenshots for identifying details. Build public packages from a clean checkout with the unchanged example configuration.

## Address configuration

Outage schedules are optional. The shipped configuration uses central Kyiv for weather and leaves `address` empty. With a blank address the schedule is unavailable and no address lookup is sent. You can hide the panel under **Опції → Віджети**.

To enable schedules, close the app and edit **only the reader’s** `applications/pocketdash/config.json` as UTF-8. Replace the empty address with a Ukrainian street name, comma and house number, following the fictional example `"address": "Тестова, 20"`. Keep the other fields and valid JSON syntax. Set the clock and time zone to Kyiv, restart and tap **Оновити**. Verify the group against DTEK. If the app stops opening after an edit, restore the packaged configuration.

PocketDash first requests the [official Kyiv page](https://www.dtek-kem.com.ua/ua/shutdowns). When the form is available, it sends the street and city to DTEK and selects the exact house locally. **20** and **20В** are different buildings. The app accepts one DTEK group for that house. A direct reassignment replaces the previous group and is remembered in `dtek-address.txt`. An ambiguous or missing building in a successful lookup disables the saved selection. Legacy YASNO settings remain readable for upgrades and cache compatibility. PocketDash makes no requests to YASNO.

If a browser check blocks access or the connection fails, PocketDash can select the confirmed group in the daily data embedded on the page or in the [public Kyiv copy](https://github.com/uapowerguardkit/outage-data-ua/blob/main/data/kyiv.json). The public copy receives no address. Its last successful check must be within 30 minutes. **КОПІЯ** shows the check time and **План** shows when DTEK published the schedule. A plan published yesterday can still apply today. A temporary connection failure or a delayed copy leaves the previously verified timeline visible with a warning. It cannot supply a live countdown. When an update is overdue, the reader allows five minutes for a slow transfer before showing the warning. Tap **Оновити** to check sooner. There is no additional background timer. A wrong date, an invalid current row or an unknown group cannot produce a countdown. Tomorrow remains unpublished until its row appears.

This integration covers Kyiv city, region 25 and DSO 902. A successful direct DTEK lookup is required before the backup can work for a building. The app adds the prefix `вул. ` when absent.

## New in v0.7.5

When a RIVER 2 Max is listed online but returns 1006, open **Пристрої → EcoFlow → Вхід RIVER**. Confirm the optional account connection and enter the email and password used in the EcoFlow phone app on the reader. Keep the existing Developer keys. The DELTA 3 Max continues to use its normal signed requests.

- This is an experimental, unofficial, read-only connection. The reader uses the selected region and reads the device list for the signed-in account over HTTPS. It matches the full RIVER serial from discovery. No third-party server, MQTT stream or continuous Wi-Fi connection is required. Account features and the device-list format can change.
- The card displays the battery level if the list includes it. The displayed time is the local fetch time. Cloud data may lag. Power and AC state appear only if the account supplies recognized measurements. Dashes indicate missing data. The card estimates direction only from both power totals. The account connection cannot switch sockets. If the service omits the charge level, **Акаунт не передав рівень заряду** will appear.
- After matching the station, PocketDash saves the session, email and password in a separate encrypted profile record. **Лише цей сеанс** indicates a storage failure. A 401 prompts one renewal and a single readback. If EcoFlow rejects the new session, automatic login stops. A 403, a network failure or an offline report does not trigger a password retry. The reader cannot complete additional login challenges.
- **Вийти з RIVER** removes the local account record and restores the Developer connection. **Видалити ключі** removes both EcoFlow records. Other device accounts stay connected. Anyone using the unlocked reader can view the configured stations.
- Opening this page, manual refresh and ten-minute updates while visible use the existing timer. The scheduled pause still applies. To refresh during the pause, use the footer **Оновити**.

The account integration follows the [community device-list example](https://gist.github.com/Reelix/72686cab818c08b2f0a2ce5cee26b82e). It has been tested using local simulated replies. Real-model support for these measurements remains unverified.

## Changes in v0.7.4

- On a RIVER 2 Max refresh, EcoFlow can list the station online and then reject the full readings request with code 1006. PocketDash checks once per app session whether the same account can read a limited set of measurements. If that succeeds, **Лише перегляд** means the smaller request supplies readings only. This mode never enables AC switching. The DELTA 3 Max continues to use its usual request.
- **Дані · 1006** identifies a reading error. **EcoFlow обмежив доступ** appears when EcoFlow explicitly reports a restriction. Ask EcoFlow support to check Open Platform access for your RIVER 2 Max in that region. If the service returns no recognized explanation, the card says **Показники недоступні**. PocketDash never displays the full server message.
- EcoFlow keys and the selected region are now saved to the reader's encrypted profile store immediately after entry, even if you close the page before discovery completes. Existing saved accounts are compatible. Anyone with access to the unlocked reader can use the configured controls.

## Changes in v0.7.3

- The outage widget now follows the selected 15, 30 or 60 minute interval from the last successful download. A copy that was a few minutes old when downloaded no longer disappears before the next scheduled check. The app still rejects incoming copies checked more than 30 minutes ago.
- If an update is overdue or fails temporarily, **План застарів** identifies the last verified schedule for that date. The timeline, time pointer and detail rows remain available. The countdown and address-specific start and restoration estimates return only after a successful update. Tap **Оновити** to check sooner.
- At midnight the reader can show a previously received plan for the new day if DTEK had already published it. Missing or invalid group data still hides the affected schedule. The app keeps this information in memory while running. The fix adds no extra network requests or disk writes.

## Changes in v0.7.2

- After upgrading, open **Бойлер → Увійти знову** outside the network pause. If signed out, tap **Увійти**. Enter the Ariston NET email and password on the reader. Verify the measured temperature and **Автовхід** in the header. Earlier versions saved only a token. On a multi-device account with no reconnect button, sign out once, sign in and reselect the correct boiler.
- After a verified sign-in, the reader encrypts the email, password, token and selected device together for the current PocketBook profile. Anyone with access to the unlocked reader can use its controls. **Вийти з акаунта** or hiding the widget removes the record. If protected storage is unavailable, the session works in memory only.
- A 405 on a device list or temperature read can indicate a rejected session. The app can try one new login, check the same boiler and read again. There is a one-hour cooldown between automatic attempts while running. The app adds no background timers. A failed sign-in or repeated 405 may require **Увійти знову**. A repeated error can also indicate a service issue. The detail page distinguishes **вхід**, **список бойлерів** and **показники**.
- When only the optional Boost settings request returns 405, the measured temperature remains available and the missing target stays unknown. Power and mode commands never trigger automatic renewal or replay.

## Changes in v0.7.1

- PocketDash uses DTEK Kyiv for the address group and daily schedule. The legacy YASNO group is ignored for this lookup.
- Tap **Оновити**, open the outage panel and check the group and date. A direct address response can include the reported start and estimated restoration time in a separate line. The graph always shows the plan.
- If DTEK requests a browser check or cannot be reached, the dashboard can use a recent public copy for the confirmed group. **КОПІЯ** and a time identify it. The copy can lag behind DTEK. PocketDash checks its age when downloading it.

## Changes in v0.7.0

- **Опції** has six sections. Each tile shows a setting or a description. Use **‹ Опції** or the physical Back key to return. **Джерела** is inside this menu.
- **Віджети** groups visibility and update intervals. **Екран та підсвітка**, **Енергозбереження** and **Пауза оновлень** each have a separate screen.
- **Орієнтація** selects 0°, 90°, 180° or 270° clockwise. The footer rotates by one quarter turn and saves the new position. **Типові налаштування** asks for confirmation.
- During a scheduled pause, the footer **Оновити** on the dashboard requests all enabled widgets once, including alerts and a connected heater. The alert button requests the status and map only. On **Пристрої** the footer checks signed-in Tapo devices. On EcoFlow or the expanded boiler page it checks just those readings. Device commands remain disabled. No tap changes the pause schedule.
- The outage detail screen and **Опції → Джерела** identify a public copy with **ДТЕК · копія**.

## EcoFlow stations

Open **Пристрої → EcoFlow** beside the Ariston row. This page monitors one **DELTA 3 Max** and one **RIVER 2 Max**. The reader uses HTTPS directly with the EcoFlow Open Platform. Both stations must be registered on the account that owns the developer keys. There is no local Bluetooth or LAN fallback.

1. Wait for approval from [EcoFlow Developer](https://developer.ecoflow.com/). Check the date, time and time zone on the reader. Signed requests use the current time.
2. Choose **Регіон · ЄС** for the [European portal](https://developer-eu.ecoflow.com/) or tap the region to choose **Світ** for global keys. The selected service is the only one contacted.
3. Tap **Підключити EcoFlow**. Enter the Access Key and then the Secret Key on the reader. Both entries are masked. Never send keys or device serial numbers in chat or put credentials in config.json.
4. **Ключі збережено** confirms that the reader could load the encrypted record. **Ключі лише на цей сеанс** means protected storage failed. Check free space and the active reader profile. To change the region, replace keys or pair a replacement station, tap **Видалити ключі** and confirm. Leaving the page, closing the app and a station error all preserve a saved login.
5. Compare the battery levels and AC indicators with the EcoFlow app before testing controls. **Оновити** in the footer reads both stations. The separate button in the top alert badge still updates only the air alert.

### Readings and controls

- Outside quiet hours, opening this page or returning to it in the foreground starts a read. The page polls every 10 minutes while visible and accepts manual refreshes. Leaving the page cancels pending actions. The scheduled network pause covers EcoFlow. When the pause ends a visible page reads fresh values once.
- The battery bar shows state of charge. **Вхід** and **Вихід** are total input and output watts. **≈** marks a charge state inferred from net power, using a 5 W dead band. A power estimate can differ from battery current during bypass. Unknown readings use a dash. **Було** marks the last local reading when the service is unavailable or stale.
- **Увімкнути AC** or **Вимкнути AC** operates all AC outlets of just the selected station together. Confirm within 30 seconds. The reader verifies the bound serial, online status and AC state again before sending. It makes at most one write and reads back the state after about three seconds. If the result is uncertain, the screen shows **Зміну не підтверджено**. Verify actual power in the EcoFlow app and refresh before making another change.
- A missing or duplicate model, an unfamiliar serial prefix, or incomplete data blocks switching. Discovery recognizes the standard DELTA 3 Max (D3N) and RIVER 2 Max (R61) families. It ignores the Max Plus and never uses editable device aliases for routing. **Лише перегляд** indicates the station reported too little information for an AC change.
- For the RIVER, the API uses a combined AC configuration. PocketDash reads the current voltage, frequency and X-Boost state immediately before switching and echoes those values. It skips the command if any setting is missing or outside the supported range. Do not change settings from a second controller during the operation.
- Check the region, device time, keys and developer approval if the account fails to load. The card header identifies the failed step with **Список** for discovery, **Дані** for readings or **AC** for an unconfirmed AC operation. Share only the model, step, code and short Ukrainian diagnosis when reporting a problem. The latest values are cloud reports and may lag behind a physical change.

### RIVER 2 Max compatibility

When no separate RIVER account is connected, the usual reading uses GET on /iot-open/sign/device/quota/all. If it returns API code 1006 during a refresh, the reader can make one signed POST to /iot-open/sign/device/quota with only six fields for the battery, input sources, total output and AC status. Both calls use the same keys, region and bound serial. EcoFlow decides which queries are available. A failed secondary query leaves the original error visible and further refreshes use the full query. A successful secondary query replaces the full query for the session. Restart PocketDash to try full access again. The reader never sends this secondary request during a power change. Only a confirmed AC operation can send a PUT.

### Integration references and limits

The [general API](https://developer.ecoflow.com/us/document/root?id=2058828162669383681) describes signed queries and device discovery. The [DELTA 3 Max](https://developer.ecoflow.com/us/document/PP?id=2059180645564452865) has its own AC command and charge direction values. The [River 2 protocol](https://developer.ecoflow.com/us/document/PP?id=2058829039341834242) is documented for Pro. The RIVER 2 Max adapter uses the matching fields from [River 2 family integration experience](https://github.com/LM1LC3N7/gladys-ecoflow). Actual API permissions and responses may vary by region, account and firmware. Tests use simulated responses. Neither station has been tested on physical hardware for this release.

## Ariston recovery in v0.5.5

A power cut can leave the boiler unreachable. PocketDash talks to Ariston NET over HTTPS. An offline report, a connection failure or an HTTP 500 response leaves the saved session in place. If an older version already removed the session, sign in again once on the reader.

- After a single HTTP 401 or 403 during a session, the latest reading is marked stale and device controls stay disabled. Wait for the usual update or use **Бойлер → Оновити**. PocketDash will check the account's list of heaters before reading the selected device. This does not start an extra timer or bypass the scheduled pause.
- A second 401 on the account list following a 401 can also trigger the renewal check. **Увійдіть (401)** means manual sign-in is needed. A single 401, a timeout or a disconnected heater does not erase a login.
- An unconfirmed power or mode change is never repeated automatically. Check the current state before deciding whether to try again.

## Changes in v0.5.4

- Check **Опції → Джерела**. **Адреса ДТЕК** indicates a missing or ambiguous building match. **Немає плану ДТЕК** means the official data did not provide a usable schedule. **Копія недоступна** indicates an invalid or expired backup.
- **Опції → Пауза оновлень** controls a daily network pause. It starts enabled from **00:00 to 07:00** local reader time, including on upgrade from v0.5.3. Edit hours and minutes in five-minute steps, or turn off **За розкладом**. The window can cross midnight. Pick different start and end times.
- During the pause, automatic updates stop. An ongoing transfer is asked to stop. **Пауза до HH:MM** in the footer shows the end time. A manual request can connect to saved Wi-Fi and use the network for one update. The schedule leaves system Wi-Fi settings and other apps alone.
- The clock, battery meter, backlight schedule and local navigation keep working. Data ages normally. Expired readings and outdated plans are marked stale. Continue to use official alerts.
- On the first active tick at or after the end time, due feeds refresh together. Missed intervals do not create a backlog of requests. Alerts and manual-only rates stay manual. Tapo reconnects only on **Пристрої**. PocketDash never queues a control command for later.

## Automatic sign-in since v0.5.3

If upgrading from v0.5.2 or earlier, sign in once to Ariston NET and Tapo on the reader. Wait for the boiler, lamp and plug to show a successful reading before closing the app. Version 0.5.2 discarded both sessions on exit.

- **Ariston NET** resumes with the saved token. The first refresh checks the selected gateway against the account. From v0.7.2 a new sign-in also enables encrypted session renewal.
- **Tapo** reconnects only when you open **Пристрої**. Each verified IP, protocol and device identity has a separate encrypted record. The lamp and plug establish new sessions and have to return a fresh reading before controls become available. PocketDash never saves or repeats pending commands.
- **Вийти з акаунта** clears the boiler login. Hiding the boiler widget also clears it. **Вийти з Tapo** removes both Tapo logins while retaining the configured IP addresses. A network outage does not sign you out.

Anyone with access to your unlocked reader can operate connected devices. Use the devices page only on a trusted home network. Sign out of all connected accounts before sharing the reader, moving to an unrelated network or removing PocketDash. After a deletion warning, check the storage and confirm sign-out by reopening the app before sharing the reader.

PocketDash stores encrypted, authenticated `pd-auth-*.bin` records in `applications/pocketdash/`. The app uses AES-128-CBC with a random IV, HMAC-SHA256 and distinct encryption and authentication keys derived from a random seed, the reader identity and the current profile when available. InkView stores the seed through its secret API in `system/config/pocketdash-accounts.cfg`. This depends on the firmware and is not a hardware security guarantee. Keep both the records and the configuration private. If InkView cannot save or read the key, PocketDash shows **Автовхід недоступний** after a login attempt and uses memory only. An invalid record is rejected.

## Devices and dashboard

### Пристрої — Tapo and Ariston

Open **Пристрої** beside **Головна**. The Ariston row shows the measured temperature, target, heating state, mode and reading time. Tap it to open the existing boiler controls. The physical Back key returns to the device page. The boiler widget and the configured refresh interval on the main dashboard are unchanged. If you previously hid the boiler, enable it under **Опції**.

#### Connect the lamp and plug

1. Set up the L530 and P115 in Tapo first. Reserve the two IPs in the router if possible. Connect the reader to a trusted Wi-Fi network that can reach the devices. A guest network with client isolation can block this.
2. Tap **Ввести IP** under each card and enter the private IPv4 address without a port or URL. You can use just one device. Enter `0` to clear an address.
3. Tap **Перевірити**. This checks only the entered addresses, without a password or a power command. The card displays KLAP, AES or TPAP on success. This checks a protocol handshake only. Confirm that the IPs belong to your devices before signing in, particularly with legacy AES.
4. **Увійти** is always visible. Tap it to check the IPs if needed and open the keyboard once a supported device responds. Enter your Tapo email with its original capitalization and your Tapo password on the reader. After authentication the app reads each model, identity and state. If the app rejects credentials, use **Вийти з Tapo** to clear the session before retrying. Some firmware versions require Third-Party Compatibility in the Tapo phone app. Review the warning in Tapo before enabling that setting.
5. Verify the readings against the Tapo phone app before sending commands. **Оновити** in the footer checks both Tapo devices. **Оновити стан** on the left of a card reads only that device. Both actions clear any pending power confirmation. If a previously unreachable IP passes its first check, tap **Оновити стан** to read it. The other device stays usable during an outage.

Only addresses and detected protocols are saved in `applications/pocketdash/tapo.json`. The client supports SMART KLAP v2, legacy AES login v2 and the TPAP account profile on port 80. Firmware can change protocol support. PocketDash saves the protocol-specific login material after a verified read. KLAP, AES and TPAP password shadow use derived values. For the TPAP variant that requires the original email and password for each handshake, the encrypted device record contains that pair. Password entry is masked and the input buffers are cleared. If an IP changes, sign out of Tapo, verify the new IP and sign in again.

#### If both cards fail before login

Check that each IP belongs to the correct device in the phone app. The setup check does not require credentials. An unsupported or unreachable IP will never trigger a password prompt by itself.

- **Доступ заборонено** means at least one method returned HTTP 401 or 403 and no supported method succeeded. Check the home network first. TP-Link offers **Me → Third-Party Services → Third-Party Compatibility** in the Tapo app. Read the [security warning](https://www.tp-link.com/en/support/faq/4416/) before deciding whether to enable it. It is optional and may not resolve the issue.
- **Невідома відповідь** means the response did not match a supported device handshake. The diagnostic line shows the HTTP status for each method. A zero means there was no HTTP status. HTTP 200 alone does not establish a valid device handshake.
- **Інший режим TPAP** means this device uses a different login profile. The added profile handles SMART account login with PAKE 2 over local HTTP, P-256 SPAKE2+, AES-128-CCM and either password shadow ID 2 or the account pair. It does not handle TLS-only, setup, shared-token or attestation profiles. The implementation follows the [community protocol reference](https://github.com/python-kasa/python-kasa/pull/1592).
- **TPAP недоступний** means the required OpenSSL functions were unavailable. Other integrations remain usable. For login errors, stop and check your account in the official app before signing in again.
- To report an issue, share only the card message, HTTP codes and firmware versions. Never include the email, password, session tokens or a network capture.

#### Controls and power use

The left button always checks the device or updates its reading. The right button requests a power change only when the reading is current. Tap the separate confirmation above the buttons to apply the requested change. A second tap in the original power button position cancels the request.

- **L530** — use **Увімкнути** or **Вимкнути** and confirm on the same card. When lit, tap the brightness strip for 1–100% or use the five-point buttons. One release sends one level change. Brightness cannot turn on a lamp that was off at the pre-check.
- **P115** — confirm power changes on the plug card. The plug supplies instantaneous watts, plus today's and this month's kWh where available. Missing values display a dash. The fallback watts reading can be less precise.
- Only the open device page polls the plug, every 15 seconds. **Пауза вимірів** pauses it. After five minutes of inactivity the page pauses automatic readings until **Відновити**. Battery saver opens this page with polling paused. Opening the page while signed in reads the devices once. The lamp updates on entry, manual refresh and commands. Leaving the page stops Tapo polling. There is no background discovery.
- Power confirmation expires after 30 seconds. Readings older than two minutes or marked offline require a refresh. Commands use a fresh status and identity check. After a write the app reads back the requested value. If a result is unclear, check the device in Tapo or refresh before trying again. Leaving the page can cancel pending work but cannot recall a command already sent. The app does not retry writes.

#### Away from home

The addresses must be reachable from the reader. PocketDash has no direct TP-Link cloud login or built-in VPN client. A travel router that routes its Wi-Fi clients to a trusted home VPN can carry the same private IP traffic.

1. On a supported home router, configure a VPN server with access to your home network. Create a dedicated client profile.
2. Import that profile into the travel router's VPN client. Route the two Tapo IPs or the home subnet through the tunnel. Ensure the travel Wi-Fi subnet differs from the home subnet and that the VPN firewall allows these devices.
3. Connect the PocketBook to that router, establish the VPN, then run **Перевірити** with the usual device IPs. Leave the device ports private. Never forward the devices' HTTP ports to the internet.
4. If no VPN route is available, use the official Tapo phone app for remote control. Ariston NET continues to use its existing internet connection.

### Ariston NET water heater

PocketDash can monitor a Wi-Fi Velis and control power and supported heating modes through Ariston NET. The intended model is the Velis Pro Dry WiFi 80 EU. The integration uses the community-documented API. Its behavior on this exact model and firmware still needs a live check. No extra server or manual token setup is needed.

1. Connect the reader to a saved Wi-Fi network. Tap **Бойлер → Увійти** and enter the Ariston NET email address followed by the password in the masked keyboard. A successful sign-in enables encrypted automatic renewal. Use the credentials directly on your reader. Keep them out of chat, logs and configuration files.
2. The first check signs in, lists compatible heaters and reads the first one. If the account has several, use **Інший** to cycle through them. Verify the device name and compare the measured water temperature with the app.
3. The home tile shares a row with air quality. It shows measured °C, heating status when provided, and the time of the last successful cloud read. Tap the tile for the target temperature, estimated number of showers if available and the full retrieval timestamp. A missing measurement never falls back to the target. The cloud can return an older measurement, especially after a power or network outage.
4. **Опції → Віджети → Бойлер · Ariston** sets the normal refresh interval. While the expanded heater page is visible, the interval is always 10 minutes. Leaving it restores your saved setting. If the latest scheduled check was more than 10 minutes ago, the reader checks again when the page opens. Tap the right column to cycle from 60 back to 10 and then in 10-minute steps through 60. Each change is saved. The heater’s own **Оновити** starts a check immediately and resets its deadline. The footer refresh also checks a connected heater. The alert badge still has its own independent manual action.
5. Closing PocketDash preserves the protected login and configured interval. **Вийти з акаунта** or hiding the tile removes the login. Sign in again if **Увійдіть (401)** appears. The full plant list and heater readings stay in memory.

#### Heating modes

Open **Бойлер** and check the selected heater name. The filled button shows the confirmed mode. Choose **ECO**, **Ручний** or **BOOST** and then **Підтвердити**. The 30-second prompt also offers **Скасувати**. Tapping the active mode does nothing.

- **ECO** enables the learning function. **Ручний** selects Manual and disables Eco if needed. When leaving Boost or the scheduled program, PocketDash first requests Manual and verifies the result before changing the Eco flag. Leaving a program changes the active mode. It does not edit the saved schedule.
- **BOOST** requests temporary heating. The [Velis Pro Dry WiFi manual on Ariston’s product page](https://www.ariston.com/ua-ua/produktsiyi/vodonagrivachi/elektrichni-nakopichuval-ni-vodonagrivachi/velis-pro-dry-wifi) describes a temporary 80°C target. Boost can suspend Eco learning until the target is reached. PocketDash leaves the Eco flag alone when starting Boost. It uses the reported Boost target or device maximum for the progress bar and hides the bar if neither value is available.
- A live, powered heater with a recognized operating mode is required. An offline, stale or powered-off device cannot be switched into a heating mode. The Lux profile supports Boost directly. On other compatible Med profiles, **BOOST недоступний** remains until the same gateway reports Boost during the session. If Boost is already active in Ariston NET, use **Оновити** while it is running. PocketDash does not substitute another feature or write a custom setpoint.
- Changes use the same device and connection checks as power control. Each distinct request is sent at most once, with a fresh state check before any follow-up. After **Режим не підтверджено**, refresh the heater and check Ariston NET. The heater may have completed the first step before the interruption. No command is replayed on reconnection.

#### Power, heating and offline status

- The segmented bar compares the measured temperature with the setpoint in °C. At 52.5°C with a target of 60°C, the bar shows 88% and a gap of 7.5°C. It reaches 100% at the target. It does not predict heating time, energy or available hot water. The bar disappears if either temperature is missing or stale.
- Check the heater name. Tap **Увімкнути бойлер** or **Вимкнути бойлер**, then confirm the action within 30 seconds. **Скасувати** or Back dismisses the prompt. Heating demand and power are separate. A powered heater can be idle.
- PocketDash rechecks the selected gateway and current power. If it already matches, the app skips the command. Otherwise it sends one explicit on/off request. It reads the result back from Ariston NET and can repeat this read once if the update is delayed. A timeout or an ambiguous response leaves the result unconfirmed. Tap **Оновити** to check the outcome before deciding on another command.
- **Бойлер офлайн** indicates that the service reported a disconnected heater. The previous measurement and receipt time remain visible with a stale warning. Control is hidden while offline, stale, busy or missing a known power state. After reconnection use **Оновити** or wait for the next scheduled read. PocketDash never replays switch requests. A network failure after submission can leave the physical result unknown.
- The app uses HTTPS to `www.ariston-net.remotethermo.com`. It reads device and telemetry data. A confirmed tap can change power or operating mode. Use the Ariston NET app to edit the temperature setting or a schedule. Normal refreshes never send control commands. A check can also query the device list for connectivity flags. The reader relies on what Ariston NET reports, including any delay in updating the cloud. See **Опції → Джерела** for connection errors.

### Exchange history

Open **Курс валют** and select **7 днів** or **30 днів**. The two plots show official NBU rates in hryvnias per US dollar and per euro. The cash rates above the plots remain from PrivatBank. Tap either plot to inspect the same date on both charts. Tap the point again to return to today. Each chart shows the selected rate and its change since the first date of the window. Each currency has its own vertical scale. Dates without data appear as gaps.

On first use the NBU worker requests the missing range once per currency during the normal refresh. Manual-only mode waits for **Оновити**. The previous 30 calendar dates including today are stored in `applications/pocketdash/nbu-history-v1.txt`. A complete archive advances with the daily quote. If dates are missing, a later refresh requests the missing range. Changing the range or touching the graph needs no Wi-Fi. An archive failure leaves stored points and current quotes intact.

### Screen and frontlight

Open **Опції → Екран та підсвітка**. Night mode and the schedule start off on a new installation. The manual frontlight button follows the reader’s current state.

- **Нічний режим** reverses the screen colors throughout PocketDash. The light setting is independent.
- Tap **Вкл** beside **Яскравість** to turn the light on at the saved brightness. Tap **Викл** to switch it off. This works with or without the schedule.
- Use **−** and **+** for one percentage point at a time, or tap and drag the bar. The range is 3–100%. PocketDash raises a saved 1% or 2% to 3% on load and keeps other preferences. With the light on, each new value applies immediately. With the light off, changing the value only sets the brightness for the next switch-on. Dragging saves to disk once, when you lift your finger.
- **За розкладом** enables a daily local-time schedule. The default is 18:00 to 00:00 at 3%. Use the hour and five-minute controls to change either time. Start and end must differ. Overnight windows are supported. A manual on/off choice lasts across dashboard pages until the next scheduled switch.
- The schedule runs while PocketDash is in front. Hiding or closing the app or disabling the schedule restores the reader’s previous light setting. A sleeping reader can apply a missed transition on resume. No extra wake timer is used. The schedule button shows the saved setting, **Увімкнено** or **Вимкнено**. A failed brightness reading no longer disables the controls. With the light on, each new level goes directly to InkView without toggling the power. A confirmed switch-off using Home leaves the light off when you adjust the preset.
- For troubleshooting, tap the word **Яскравість**. The read-only dialog shows the two raw firmware values (**Enabled** and **State**) and the PocketDash brightness preference for eight seconds. It writes no log and starts no background checks.

### Battery statistics

Under **Опції → Джерела**, **Середній розряд** shows percentage points per hour over the current discharge period. The estimate appears after 30 minutes. Charging, a rise in the indicated charge or leaving the app resets the measurement. The session’s starting charge and Wi-Fi attempt count remain separate. A decline from 56% to 35% over 6.5 hours gives 3.23 percentage points per hour. Use longer runs for comparisons.

The footer shows approximate remaining hours after at least 30 minutes on battery and a fall of at least two percentage points. It divides the remaining charge by the average discharge rate and rounds to whole hours. It is hidden during charging and after a gauge increase. There is no persisted discharge history. **Опції → Джерела** shows session HTTPS requests, manual status requests and total time with at least one HTTP transfer in progress. Overlapping transfers count once. Connection setup by the firmware and idle Wi-Fi time are outside this measurement.

## Default updates while the dashboard is open

| Information | Automatic update |
|---|---|
| Clock, outage pointer, countdown and alert duration | Every minute on the reader |
| Weather and air quality | Every 60 minutes, configurable to 120 |
| USD and EUR, NBU and PrivatBank | Once per local calendar day, also on **Оновити** |
| DTEK Kyiv plan and address group | Every 30 minutes |
| Kyiv city status and Ubilling map | Manual alert button or a manual dashboard refresh during quiet hours |
| Water temperature | Every 10 minutes on the expanded page. Elsewhere the default is 60 minutes. Manual refresh is always available after sign-in. |

## Battery and saver mode

- The header has two touch targets. Tap **Оновити** in the top right to check alerts. Tap the city or status to open the map, including before the first check. The same top button remains available there. Outside quiet hours, the bottom refresh button and hardware refresh keys update the other sources only.
- **Опції → Енергозбереження** extends weather and air quality to 120 minutes. Manual alert checks remain available. Electricity and currency keep their configured schedules. The heater uses its saved schedule except while its detail page is open.
- The clock, alert badge and outage pointer use separate partial updates. The pointer follows the local clock every minute, including in saver mode. Moving it does not start a network request.
- Between network requests the application allows firmware-managed standby. During transfers it renews a short two-second hold. Active mode still postpones automatic power-off. The alert worker can reuse cached connection information. The firmware manages Wi-Fi between batches. The radio may stay on longer, or reuse a connection and save the cost of reconnecting.
- Open **Опції → Джерела** to compare battery level at launch and now, elapsed time and the number of Wi-Fi connection attempts made by the app. Attempts count app-initiated connections, including failures. They exclude requests sent over an already connected network. These readings are kept only for this session.

## Personalization

Tap **Опції → Віджети**. The middle column toggles each widget. The right column cycles through the available intervals. Changes are saved immediately. **Головна** returns to the dashboard. The clock stays visible and the outage pointer follows local time every minute.

| Widget | Choices |
|---|---|
| Weather | 60 or 120 minutes |
| Air quality | 60 or 120 minutes, independent of weather |
| Exchange rates | Daily with manual refresh, or manual only |
| Electricity | 15, 30 or 60 minutes |
| Air alerts | **Вручну** only |
| Ariston NET | 10, 20, 30, 40, 50 or 60 minutes |

All six widgets start visible on a new installation. Upgrading preserves existing choices and adds a visible heater tile. The heater makes no requests until sign-in. Turning off a widget stops new automatic and manual requests for that widget and skips its detail page in physical key navigation. An in-progress request may finish. If alert checks are disabled, the header explicitly says so. Re-enabling restores the manual button. If you hid alerts previously, choose **Опції → Віджети → Повітряна тривога → Так**. Old alert_seconds values are retained for file compatibility and ignored by the scheduler. The alert expiry limit stays at 75 seconds.

Use **Повернути** in the footer or choose **Опції → Орієнтація**. Closing the app returns the device to its previous orientation. **Типові налаштування → Відновити** restores the initial layout and intervals. The application reads the original `weather_minutes` value from config.json as the initial default for both weather and air quality. It defaults to 60, with 120 also supported.

The app stores changes in `applications/pocketdash/preferences.json` using a temporary file and rename. It leaves `config.json` intact. Missing or malformed preferences fall back to the configured defaults. A failed save leaves the previous settings in place and displays an error. Existing v0.2 and v0.3 users can replace only `applications/PocketDash.app` if the previous CA bundle and address settings are already installed.

## Network behavior

Save the network once in the PocketBook Wi-Fi settings. The app reuses an existing link. When a source is due and Wi-Fi is down, PocketDash asks the firmware to join silently using a saved profile. PocketDash never asks for, stores or deletes Wi-Fi passwords. The same rule applies to **Оновити**. The app no longer calls `NetDisconnect` after a download, on hide or on exit. The reader controls idle timeouts.

A connection request can complete before Wi-Fi is usable. PocketDash keeps the pending requests while the link comes up. It checks both InkView status signals and handles connection events. Backgrounding pauses transfers. Returning to the dashboard resumes missed requests. A network failure leaves the previous data marked stale. A failed link can recover on a connection event or the next retry. For transient weather, rates, air quality and power schedule failures the first retry is after five seconds. Further delays increase to a maximum of 15 minutes, with the regular update schedule still in effect. The reader build reloads DNS settings in each download thread to avoid using an old resolver after reconnecting.

### Checking failed downloads

**Опції → Джерела** shows Wi-Fi and downloads separately. **Є зв’язок** means the firmware reports a connection. After tapping **Оновити**, check the time and status for each provider.

| Status | What to check |
|---|---|
| Немає Wi-Fi | Check the saved connection in the reader’s settings. |
| DNS (6) | The hostname could not be resolved. Compare the home network with a phone hotspot. |
| З’єднання (7) or Тайм-аут (28) | Check internet access or a network login page. |
| TLS (35) or Сертифікат (60) | Verify the date, time and installed certificate bundle. TLS verification stays enabled. |
| Немає CA-файлу or CA-файл (77) | Check the configured CA file. The default path is `applications/pocketdash/cacert.pem`. |
| HTTP followed by a number | The server returned that HTTP status. |
| Формат даних | The response did not match the provider’s expected format. |
| Порожня відповідь | The response did not include data. |

In daily mode, the currency check runs on the first active tick of a new local day. Same-day cached rates survive a restart. A failed scheduled check leaves the previous values marked as stale. Use **Оновити** to retry immediately. Manual refresh also requests weather, air quality and DTEK when enabled and Ariston NET when connected. It skips alerts outside quiet hours. The expanded rates view compares official rates with the last saved earlier day, when available.

An alert is unknown on a failed request, missing region, future timestamp, or when the last successful check or upstream snapshot is over 75 seconds old. Alert status is never loaded from disk. The status comes from [Ubilling JSON](https://ubilling.net.ua/aerialalerts/) for the configured city, distinct from Kyiv oblast. After a successful status check the same worker downloads the [rednight PNG](https://ubilling.net.ua/aerialalerts/?map=rednight) with a short delay to limit requests. The endpoints can have different cache times. Diagonal hatching marks the red areas on the provider image. The map stays in RAM only and gets a stale label after expiry. If a new status arrives without a usable map, the older image is discarded. No automatic retries, startup checks, checks on navigation or checks on wake are made. A missing change time hides the duration. Weather and air data come from Open-Meteo. The European AQI and particulate concentrations are model estimates for the configured coordinates. PM2.5 and PM10 use µg/m³.

## Using the dashboard

- Tap weather to see the next 12 hours, five days, sunrise, sunset, pressure and humidity. On the overview the six icons show alternate hours. Percentages are precipitation probability.
- Tap the currency panel for precise NBU values, effective date, change and retrieval times.
- Use **Сьогодні** and **Завтра** to select the day. Tap the timeline to see exact intervals. The black segments are planned outages, diagonal stripes are possible outages, and white segments have no planned outage. The total counts only planned outages. Unconfirmed plans have no timeline. If a published day changes, the panel records when the change was seen.
- Tap the air-quality strip for EU AQI, particle concentrations and timestamps. Tap the alert badge for the region, event time, duration and last received status. The clock and date ignore taps. **Опції → Джерела** opens source diagnostics. Use **Повернути** to rotate. Touch a detail view or tap **Головна** to return.
- The physical page keys cycle through the views. OK or Menu requests an update. Back returns to the overview or exits from there. Home closes the app.

On both the dashboard and the outage detail page, a one-pixel move refreshes a 20 × 45 pixel rectangle. When the position rounds to the same pixel, the pointer needs no update. A large time jump refreshes the old and new positions separately. The countdown and active interval rows refresh only when their contents change. A new schedule or a change in freshness can redraw the outage panel.

The hourly full refresh has been removed. Day changes, navigation, screen rotation and returning to the app can still trigger a full refresh. Check for ghosting on the device, especially after several hours. If a trail appears, tap **Головна** to refresh the dashboard.

## Development and checks

The host suite requires Node.js 18 or newer, the OpenSSL development headers, libcurl, zlib and a Clang toolchain. If needed, override `OPENSSL_PREFIX` when running make. A loopback-only HTTP peer emulates TPAP, KLAP and AES with synthetic accounts, verifies encrypted requests and counts writes. The Tapo UI tests check both orientations, IP entry, cancelled login, confirmation, metering, idle pause and navigation. Preview measurements are simulated. These host dependencies are not installed on the reader.

```sh
make test
make preview
```

`make test` checks malformed JSON, Unicode configuration, provider responses, atomic handling of invalid data, alert expiry/failure, timeline boundaries, missing tomorrow schedules and ISO timestamp offsets. It also runs threaded cache, offline and resume tests with a simulated transport. The UI suite exercises delayed Wi-Fi, reconnection, error messages, idle timers, partial updates, separate air-quality and alert pages, and all 64 widget combinations in both orientations. Simulated Ariston tests cover a masked keyboard, cancelled sign-in, telemetry, credentials, session expiry, offline readings, late responses after logout, all six intervals, temporary 10-minute refresh, power confirmation, all six transitions between Eco, Manual and Boost, capability detection, interrupted changes, cloud readback, delayed results and prevention of command replay. `make preview` runs the **actual UI drawing code** against a small SVG backend and simulates taps to generate landscape and portrait overviews, day selections and detail pages. All preview water temperatures, weather, exchange and alert values are simulated. DTEK fixtures exercise hourly and half-hour transitions, missing timetables, emergency notices, a group change from 47.1 to 1.1 and stale mirror data. The old YASNO fixtures verify that another source cannot silently replace DTEK. The 16 December 2026 regression compares all 48 half-hour slots against a fixed test schedule. A simulated house response tests the reported 08:15 start separately from the planned 08:00 start. The backup test uses two rows from the public copy. The quiet-hours tests cover a full seven-hour pause in both orientations, a delayed Wi-Fi connection at midnight, and a single morning batch, isolated manual reads and command blocking. The map fixture is a [Ubilling rednight snapshot](https://ubilling.net.ua/aerialalerts/?map=rednight) from December 13, 2026. The simulated city and date in previews are independent of this image. No fixtures are installed on the reader.

See [device-validation.md](docs/device-validation.md) for the remaining checks on hardware.

## Sources and compatibility references

- [TP-Link Smart Home integration and device support](https://www.home-assistant.io/integrations/tplink/)
- [python-kasa SMART protocol reference and device fixtures](https://github.com/python-kasa/python-kasa)
- [TP-Link VPN client and server guide for travel routers](https://www.tp-link.com/de/support/faq/4090/)
- [Community Ariston NET API client](https://pypi.org/project/ariston-net-api/) for the Velis API and heater types.
- [PocketBook 626 firmware 5.20 manual](https://support.pocketbook-int.com/fw/626/ru/5.20.425/manual/User_Manual_PocketBook_626_RU.pdf)
- [Official PocketBook SDK, 5.19 branch](https://github.com/pocketbook/SDK_6.3.0/tree/5.19)
- [Official InkView header](https://github.com/pocketbook/SDK_6.3.0/blob/5.19/SDK-A13/usr/arm-obreey-linux-gnueabi/sysroot/usr/local/include/inkview.h)
- [Open-Meteo forecast documentation](https://open-meteo.com/en/docs), attribution CC BY 4.0. Free API subject to its non-commercial usage terms
- [Open-Meteo Air Quality API](https://open-meteo.com/en/docs/air-quality-api) with CAMS ENSEMBLE forecasts and Open-Meteo attribution
- [NBU historical rates API](https://p4.bank.gov.ua/admin_uploads/article/Instr_API_KURS_VAL_data.pdf)
- [NBU exchange-rate endpoint](https://bank.gov.ua/NBUStatService/v1/statdirectory/exchange?json)
- [PrivatBank public cash-rate documentation](https://www.liqpay.ua/doc/api/public/exchange)
- [Ubilling aerial alerts API documentation](https://wiki.ubilling.net.ua/doku.php?id=aerialalertsapi)
- [DTEK Kyiv daily outages](https://www.dtek-kem.com.ua/ua/shutdowns)
- [Public DTEK data copy](https://github.com/uapowerguardkit/outage-data-ua)

Public website endpoints may change without notice. Schema changes or access restrictions should result in an unknown/stale state and may require an adapter update.
