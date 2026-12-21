# PocketBook 626 device validation

Target firmware is U626.5.20.1157. Follow the [build](../README.md#build-the-device-app) and [installation](../README.md#install-or-update) instructions. First check that a fresh configuration shows no outage schedule. For live outage tests, configure an address privately on the reader and confirm a direct lookup before testing fallback. Versioned sections describe regression scenarios for the indicated releases. Use simulated data for automated checks.

1. Build the ARM bundle. Check `file dist/PocketDash.app` reports an ARM Linux ELF and confirm dependencies using the SDK's `readelf -d`. Resolve SDK/linker errors before installing.
2. Launch from the stock Applications screen. Tap **Повернути** to switch from landscape to portrait and back. Check the Ukrainian labels, footer controls, hour labels and panel edges in both orientations.
3. Open weather and currency details by tapping each panel. Rotate on each detail page and confirm it stays open. Return to the overview. Use physical page keys, then close and confirm the previous device orientation is restored.
4. Verify clock/date/timezone against the reader's system settings, including midnight. Confirm the foreground app continues updating beyond the device's normal sleep timeout.
5. Connect Wi-Fi. Compare Open-Meteo observations, NBU effective dates and PrivatBank cash rates with each source. Check that TLS works with the bundled CA roots without disabling verification.
6. Tap **Оновити** inside the alert widget. Compare the header to the Ubilling city entry (`м. Київ`). Tap the city to inspect the map and event times. Disconnect and confirm stale or unknown status after 75 seconds or a failed check. Restoring Wi-Fi must not repeat the check.
7. Confirm that the reader shows the group currently assigned by DTEK to the configured building. Compare the full today timeline with DTEK Kyiv. Select **Завтра** twice and rotate. Confirm it stays shaded and displays tomorrow’s date. Tap **Сьогодні** to restore today. An unpublished schedule must remain labelled as such. Test each observed provider status, including emergency shutdowns.
8. Restart with Wi-Fi off. Cached weather and rates can remain visible within the update period. After a failed update, check for stale labels. The alert and current schedule must remain unknown until validated online.
9. Leave the dashboard active for at least 65 minutes. Check that crossing the hour and the 60th minute of use cause no full-screen flash. Look for ghosting near the clock and pointer. Check touch responsiveness during failed downloads.
10. Hide the app, wait, then return. Confirm polling and clock resume. Measure battery usage during a practical period and check the device's normal power behaviour after exit.

11. Inspect **Опції → Джерела**. Check that Ubilling shows **Вручну** and DTEK follows its configured interval. Check the pointer and countdown at a half-hour boundary. Confirm the pointer follows the local clock while Wi-Fi is off and the schedule is still fresh. Repeat in landscape and portrait, on the home and detail pages. It can take two or three minutes to move a pixel. Check for leftover marks on black bars, striped intervals and hour lines. On the detail page, verify the active row changes at the right minute, even when the marker stays on the same pixel. Tomorrow’s plan should have no pointer.
12. Begin disconnected with a saved network. After a download, check for a second password request or a forced disconnect. Repeat with an existing connection. Leave PocketDash running for at least ten minutes without pressing the alert button. Confirm the Wi-Fi attempt counter stays constant while connected. Measure one hour of battery use in each case.
13. Check that the weather and European AQI timestamps update hourly. Repeat with weather_minutes set to 120. Confirm failure of the air-quality source leaves the weather visible.
14. Restart the app on the same day and confirm there is no second automatic request for exchange rates. Tap **Оновити**, check both retrieval times, and check again at midnight. After a second date with data, compare the displayed change with the saved earlier day.
15. Open the outage intervals and check the current highlighted row, daily total, and absence of any claimed restoration at midnight. Confirm a change to a published plan shows its detection time.

16. In both orientations, tap the air-quality strip and the alert badge to open their respective detail screens. Check that clock and date taps have no effect and that **Опції → Джерела** opens diagnostics. Rotate, tap Back and test the alert expiry on its detail screen. Verify that an expired status has no ongoing duration.

17. Open **Опції → Віджети** in both orientations. Check visibility and interval controls. Tap **Головна** and verify that hidden widgets are absent, the remaining widgets open the right screens and page keys skip hidden details.
18. Set independent weather and air-quality intervals, manual currency mode and a different outage interval. Verify **Опції → Джерела** and confirm no new requests for hidden widgets. In manual currency mode, compare the retrieval times before and after **Оновити**.
19. Turn off the alert widget. Verify that the header says checks are disabled. When turned back on, check that the status is unknown until the next valid response.
20. Restart PocketDash with portrait selected. Confirm the orientation, widget choices and intervals persist. Restore defaults and verify that your address and other config.json values are unchanged.

## Battery comparison and manual alerts for v0.4.3

1. Back up the old app. Install v0.4.3 over v0.4.2, leave the frontlight off, unplug the charger and set weather, air and power intervals to 60 minutes. Enable the alert widget, then leave the dashboard open.
2. Check the local clock and outage pointer. Open **Опції → Джерела** after eight hours. Without a manual check the alert counter should be zero, including across sleep and reconnection.
3. For a longer run, open **Опції → Джерела** at the end of the same 6½-hour period as the baseline. Record both battery levels, session duration and Wi-Fi attempts. Use the home screen during the test. A different starting charge or battery gauge rounding can affect a short comparison.
4. Repeat with **Енергозбереження** active. Weather and air should show 120 minutes. Outside quiet hours, use the header button for alerts. Repeated taps while a request is in progress should be ignored. Verify both themes and orientations. The bottom refresh button must leave the alert counter unchanged.
5. After at least 30 minutes and two points of discharge compare the hours beside **АКБ** to the remaining charge divided by the average rate. Charging should remove the estimate. Compare **Запитів HTTPS**, **Перевірок тривог** and **Час запитів** before and after a successful alert check. Without other transfers expect two more requests and one more check.

Host tests count the duration of sleep-prevention requests under simulated timing. Only hardware tests can establish actual battery life or timer behavior on this firmware.

## Reconnection checks for v0.4.0

1. Save the Wi-Fi profile in the system settings. Open **Опції → Джерела** and tap **Оновити**. Verify the timestamps for active providers. Use the separate top button to check alerts. The alert time is the upstream snapshot time.
2. Simulate a connection delay of five to ten seconds. Confirm all requested feeds complete after joining. Return from the system Wi-Fi settings while a refresh is pending. Verify missed requests resume without another tap.
3. Test with a working Wi-Fi link and no internet. **Є зв’язок** can remain visible while individual rows show a DNS, connection or timeout error. Restore access and verify recovery, including the daily rates. Confirm the app never reports a successful alert check from cached data.
4. With the reader already online, hide the app and reopen it. Verify the Wi-Fi profile remains available. Repeat with saver mode enabled and confirm no alert request starts automatically.
5. If all feeds still fail, record the per-source codes and the firmware time. Compare one refresh on a phone hotspot. Keep credentials out of screenshots.

## History and display checks for v0.4.1

1. Upgrade from v0.4.0 with saved brightness 1% or 2%, a custom orientation, widget selection and schedule. Verify that brightness reads 3% and all other choices survive. Repeat with a saved value above 3% and verify it stays unchanged.
2. Tap **Оновити** with rates enabled. Compare the two NBU plots with official rates by effective date. Check the beginning and end of both ranges and select an intermediate date. Switch the reader offline and reopen. Inspect both plots with no new connection during selection. A failed archive request should leave existing data unchanged.
3. Enable **Нічний режим**. Check the header, status badges, graph, modal buttons, clock, current time marker, details and battery rows in both orientations. Inspect for ghosting after a long run. Disable night mode and confirm the original colors return.
4. Start with the frontlight off. Enable **За розкладом**. Confirm the 18:00 start, 00:00 end and 3% level on a fresh installation. Temporarily select an interval including the current time and check the brightness bar and one-percent controls. Change the end to the next five-minute mark and verify switch-off. Cross midnight, then sleep and wake the device.
5. Start with a known nonzero manual brightness. Enable the schedule, hide PocketDash and verify the original brightness. Repeat for disabling the schedule and normal exit. Confirm that other apps retain the original setting. Restore the preferred schedule.
6. Check **Опції → Джерела** with the charger connected. Unplug and wait for 30 minutes without leaving the app. Compare the displayed discharge rate with the actual percentage point change divided by elapsed hours. Reconnect the charger and confirm the estimate pauses.

## Manual frontlight checks for v0.4.2

Repeat in landscape and portrait on U626.5.20.1157.

1. With the light and schedule off, open **Опції → Екран та підсвітка**. Change **Яскравість** using **+**, **−** and the bar. The light must stay off. Tap **Вкл** and confirm the saved level takes effect immediately and the button reads **Викл**.
2. Without leaving the page, step from 3% to 4% and back, then drag from the left edge to the right. Confirm the light follows the changes while your finger is moving. Verify the limits of 3% and 100%. Look for flicker or a full screen refresh.
3. Tap **Викл**, change the level, visit **Головна** and return. Confirm the light stays off and **Вкл** uses the new level. Repeat with the schedule on during its active interval.
4. Turn the light on manually outside the scheduled interval. Change pages and wait through a clock tick. Confirm the next scheduled switch takes effect. Repeat with a manual switch-off during the active interval.
5. Start with the light on in the reader’s own settings and the schedule disabled. Change brightness in PocketDash. Confirm each step applies on the current page and the initial system setting returns when leaving the app.
6. During the active window toggle **За розкладом** off and on. The caption must follow the saved setting (**Вимкнено** or **Увімкнено**). With the light on, confirm **Викл** stays visible through a clock tick. Press **+** and **−** and check that the physical intensity changes without cycling the light.
7. Hold the hardware Home button to turn the light off, then adjust the preset. Confirm that the light stays off and **Вкл** applies the new level. Tap the **Яскравість** label before and after adjusting. If the physical output fails to follow the level, record **Enabled**, **State** and **PocketDash** in both cases. The dialog itself must leave brightness and schedule unchanged.

## Ariston NET on the Velis Pro Dry WiFi 80 EU in v0.4.4

1. Back up the reader app and preferences. Replace only the executable. Check the previous widget choices, orientation and light schedule. Confirm **Бойлер · Ariston** starts at 60 minutes and alerts stay manual.
2. With the other feeds hidden, leave the dashboard signed out for one interval. Confirm the HTTPS counter stays unchanged. Cancel sign-in during password entry. Reopen it and confirm the password is masked and both fields start empty.
3. Sign in on the reader. Compare the heater name and measured temperature with Ariston NET. Check the setpoint separately. Confirm that the phone shows no configuration changes. If multiple heaters are present, use **Інший** and confirm the previous reading clears while loading.
4. Tap the heater's **Оновити** twice quickly. Confirm one request, an updated timestamp, no alert request, and a partial repaint. Return home and check the clock, air-quality tile and outage pointer in portrait, landscape and night mode.
5. Select 10 minutes. Verify one automatic check at the deadline. Cycle 20, 30, 40, 50, 60 and back to 10. Restore 60 and check that this choice survives restart. With a valid saved token the selected gateway should return automatically.
6. Disconnect Wi-Fi and request an update. The prior reading must stay marked stale with its original time. Restore the connection and check manually. Sign out during a transfer, hide the widget and re-enable it. No later response may restore the old session or temperature.
7. If an error occurs, record only the PocketDash status or HTTP code and firmware version. Keep account details, tokens and device identifiers private.

## Heater control and temporary refresh in v0.4.5

1. Start with v0.4.4 settings, the normal heater interval at 60 minutes and a signed-in account. Confirm that opening **Бойлер** shows 10 minutes and the saved 60 minutes. Leave after a successful refresh and check that the next background check follows the saved interval. Repeat at 20 minutes, including a rotation and a foreground change.
2. Compare the displayed temperature and setpoint with Ariston NET. Check that the bar shows the measured-to-target ratio, caps at 100% and disappears for stale readings. Confirm the display in night mode and both orientations.
3. Confirm the selected device name. Open the power prompt, cancel, and verify unchanged power in the mobile app. Repeat with Back and after the 30-second timeout. A double tap at the original button position must never confirm a command.
4. Only when a real power change is intended, confirm it on the expanded page and compare the resulting state with Ariston NET. Verify that idle heating and power off look different. Confirm that no temperature, mode or schedule was edited.
5. While the heater is disconnected, refresh the page. Check that stale data retains its original time and the switch is unavailable. Restore connectivity and use **Оновити**. Reconnection must never replay a previous command. A reader Wi-Fi failure should have its own status.
6. If the app reports **Зміну не підтверджено**, check the device in Ariston NET and refresh the page before taking further action. Record the displayed status and firmware version only. Never share account secrets or gateway identifiers.

## Ariston NET operating modes in v0.4.6

1. Open **Бойлер** with an online, powered heater. Compare the active mode, target temperature and heater name with Ariston NET. Verify the 10-minute detail interval and the original configured interval on exit. Check portrait, landscape and night mode.
2. Tap the active mode, double-tap another mode in place, use **Скасувати**, wait for confirmation expiry, use Back, then background and resume. No change should be sent in these cases.
3. For an intended mode change, verify the heater name before confirming. Compare the final state in the phone app. Check that **Ручний** turns off Eco, **ECO** enables it, and **BOOST** leaves learning preferences intact. The Boost confirmation warns about temporary heating up to 80°C on the Velis Pro Dry WiFi.
4. Verify that progress uses the device’s Boost target or maximum, without reusing a lower Manual setpoint. After Boost, check that the next refresh highlights the new state.
5. While the device is offline or off, check that no active mode buttons appear. Use the test transport for interrupted mode changes and timeouts. An unknown or stale result must never cause a replay when the reader reconnects.
6. Check a second gateway if available. Support observed on one gateway must not enable commands for a different heater. Keep credentials and device identifiers out of screenshots and diagnostic reports.

## v0.5.0 devices

1. Back up the old executable. Confirm the main boiler card survives the update. Check footer targets, night mode, portrait and landscape. Open the boiler from **Пристрої**, then press Back and verify that **Пристрої** returns.
2. In the Tapo phone app, confirm the IP for each model. Use **Перевірити** with each device separately. Confirm this never changes power. Verify any offline device leaves the other card usable.
3. Cancel the masked keyboard, then sign in using the correct account. Check `tapo.json` contains just two IP and protocol pairs. Never attach credentials, session data or network captures to bug reports.
4. With the lamp off, tapping brightness should leave the lamp off. Confirm lamp power on and compare the strip and +/- steps with the phone at 1%, 50% and 100%. Check that a cancelled or expired power confirmation has no effect.
5. Use a nonessential test load for the P115. Compare watts and available energy totals with Tapo. Verify power off and on using separate confirmations. Check the timestamp advances roughly every 15 seconds while viewing **Пристрої** and stops during pause, after five idle minutes, on other pages and in the background.
6. Turn off the device Wi-Fi during a read. Confirm that the last reading is marked as unavailable and cannot be used to switch. Restore connectivity and refresh. Check that reconnecting never repeats a previous command. Sign out and restart, verify a new login is needed.
7. For remote use, confirm the VPN route to both IPs, then repeat the read-only test before any control. Test without VPN only on a trusted network. Verify no public Tapo port is required.

## v0.5.1 connection checks

1. With no saved addresses, verify that **Увійти** is visible and asks for an IP. Enter either address. Tap **Увійти** directly and confirm the keyboard opens only after the protocol check succeeds.
2. Repeat with both IPs and with just one reachable device. Verify a manual **Перевірити** never opens the keyboard or changes device state. Sign in and compare the lamp and meter readings with Tapo.
3. Check that a failed connection shows its diagnostic codes without a password prompt. After an incorrect password, do not force retries. Use **Вийти з Tapo** and verify the device account in the official app.
4. Confirm automatic checks stop on page exit. Check that the saved configuration file contains only IP addresses and protocol numbers. Validate both orientations and the existing Ariston card.

## v0.5.2 refresh and power controls

1. In both orientations, pause live readings. Wait two minutes for both readings to expire. On each card, tap **Оновити стан** and tap the same spot again as the new reading appears. Verify that only the selected timestamp changes. No power question should appear.
2. Tap **Оновити** in the bottom bar twice. Check that both readings update and both devices keep their original power state.
3. Start a power change on each card without confirming. Try the same card's refresh, the other card's refresh and the footer refresh in separate runs. The question should close and no switch should occur.
4. Verify that another tap on the original power button cancels. Only the separate confirmation above the buttons should change power. Check that a stale or failed reading leaves power unavailable.

## v0.5.3 account recovery on the PocketBook 626

1. Install over v0.5.2, sign into both accounts and wait for all three readings. Select the intended heater if several are listed. Note the current device states. Do not include account data or files in test reports.
2. Close via the footer, reopen and stay on **Головна**. Verify a fresh reading for the same boiler without a keyboard. Verify there is no Tapo polling on the dashboard. Open **Пристрої** and check that both devices refresh automatically with no control confirmation or power change.
3. Reboot the reader and reopen. Repeat while disconnected, then reconnect on the home network and tap **Оновити**. Verify controls remain unavailable before a successful reading. Restart again and check that neither login was lost.
4. Use **Вийти з Tapo** and restart. The boiler still refreshes. Tapo requires a login, with both IPs retained. Sign into Tapo, wait for readings, then sign out of the boiler and restart. Check that Tapo still works. Repeat after hiding the boiler widget.
5. On a test profile, check access to another profile's saved logins is unavailable. Switch back and confirm the original accounts can reconnect. If **Автовхід недоступний** appears, record the reader model and firmware only. Verify that restarting then requires manual sign-in.

## DTEK Kyiv and scheduled network pause

1. Upgrade by replacing only the executable. Keep the existing configuration. Verify **Опції → Джерела → ДТЕК** or **ДТЕК · копія**. Compare the current group for **20** with the [DTEK site](https://www.dtek-kem.com.ua/ua/shutdowns). The entry **20В** is separate.
2. Under **Опції → Пауза оновлень**, confirm the default 00:00–07:00. Try a short window containing the current time. Check the footer end time and restart during the pause. Check the backlight schedule, settings and logins still match the previous configuration.
3. During the pause, leave a due widget visible, open **Пристрої**, then hide and resume the app. Verify unchanged connection and request counters without manual input. On **Головна**, use the footer **Оновити** and verify one batch including alerts and no disabled widgets. Wait five minutes. Confirm the pause stays active, the counters stop and the alert expires. Repeat with the header button for alerts only. Open each device page and refresh its readings. Verify no control commands or repeated reads.
4. When the window ends, confirm overdue feeds refresh once, manual alerts remain manual and no control action is sent. Check the lamp and plug refresh only while **Пристрої** is open. Check a window crossing midnight and **За розкладом → Вимкнено**.
5. For a battery comparison, record charge, connection attempts, request count and elapsed time at both ends of two comparable nights, with the pause disabled and enabled. Keep the backlight, widget intervals, Wi-Fi conditions and open page the same. Use the change in battery percentage points divided by elapsed hours for each night. The in-app discharge rate covers its full measurement period.

## v0.5.5 Ariston session recovery

1. Sign in and wait for a fresh boiler reading. When the boiler is unavailable, check **Джерела → Бойлер · Ariston**. Record the message, app version and time only. Avoid sharing account or device details.
2. During a normal outage, verify the last reading becomes stale when the first check fails and the controls are unavailable. After recovery, use **Оновити** or wait for the next scheduled refresh. Confirm the same heater returns. Do not deliberately cut power for this test.
3. In the simulated network tests, exercise a single 401, 403, 500, timeout and an offline response. Check that no additional login, timer or write occurs and that a later successful account check restores normal monitoring. Verify a second 401 on the account list removes the saved token, including after restarting the app.
4. If a token-only session is rejected twice with 401, check that **Увійдіть (401)** appears. Sign in and confirm a new reading. Check Tapo independently.

## v0.6.0 EcoFlow verification on a PocketBook 626

Use a test load that can safely lose power. Leave critical equipment disconnected for the first AC checks. Keep identifiers, passwords and keys out of test records.

1. Install the executable over v0.5.5. Check that Ariston and Tapo still have their saved accounts. Open **Пристрої**, then tap **EcoFlow** in both orientations. The rest of the Ariston row must still open the boiler.
2. Before connecting, wait ten minutes. No EcoFlow requests should be made. Select the account region and enter the approved developer keys privately on the reader. Compare model, charge, direction, input/output watts and AC state with the phone app. Record a numeric API error if present.
3. Reopen PocketDash and the stations view. The account should resume and both readings should refresh. Verify the 10-minute visible timer and immediate footer refresh. Return to Home for at least 11 minutes and verify that EcoFlow polling has stopped.
4. For each station, open its AC prompt, cancel with Back, let a second prompt expire, then test the refresh button during a prompt. No writes should occur. Verify a confirmed switch in each direction against the physical station. Only the selected station's AC group should change. Check the RIVER voltage, frequency and X-Boost settings before and after.
5. Use the phone app to change AC while a prompt is open. After the cloud has updated, confirm the original prompt. The preflight should detect the change and skip the write. Verify that offline, stale or incomplete readings disable switching and that the other station is still readable.
6. Cross the scheduled quiet window with the page open. Verify the clock continues, no network wake is requested, and only readings resume after the window. Confirm that an interrupted AC request is never replayed after returning to the page or restarting.
7. Sign out of EcoFlow and restart. Verify the setup prompt returns and Ariston and Tapo still have their own records.

## v0.7.2 Ariston session renewal

1. Upgrade with a token-only record. Open **Бойлер**, cancel **Увійти знову** during password entry and verify the old session remains. Complete the sign-in and check **Автовхід** and the selected boiler. Compare the temperature with the phone and restart the reader.
2. Simulate 405 on the account list and the temperature read separately. Check for one login, a new device list and a new temperature for the same gateway. A different gateway, rejected password or repeated 405 must leave controls unavailable. Do not log live account credentials or tokens.
3. Check a 405 on optional Boost settings leaves the measured temperature visible and no invented target. Verify the old token-only record remains usable and encrypted credentials are removed by sign-out and hiding the widget.
4. Fail a control preflight. Check for no retry, no login and no power or mode write. Check a manual refresh after the failure and ensure it only reads device state. Confirm the normal schedule and quiet hours remain unchanged.

## v0.7.1 Kyiv address verification

1. Leave the old configuration in place, including any old YASNO group. Tap **Оновити**. Check the exact house, group and all half-hours on DTEK. The December 16 fixture uses a synthetic address and group **GPV47.1**. A later direct reassignment takes priority.
2. The dated regression expects 00:00–02:00, 08:00–14:00 and 17:30–23:00 in Kyiv. The total is 13 hours 30 minutes. The direct address fixture separately shows 08:15 as the reported start and 14:00 as the estimate. The backup must omit those live fields.
3. With a browser check, verify the public copy time in the header, the plan publication time in the details and **ДТЕК · копія** in **Опції → Джерела**. A newly received copy older than 30 minutes must never replace the last verified schedule. Check the v0.7.3 idle tests below. Check for no additional automatic requests during the pause.
4. Reject a missing or ambiguous building. Restart after a confirmed group change and a missing row. The next browser check must never restore the old group. Check both orientations.

## v0.7.0 settings and address group change

1. Upgrade with the existing configuration and choose **Головна → Оновити** outside quiet hours. Compare the group, countdown, pointer and detailed intervals with the exact building in DTEK. Repeat on the next scheduled update.
2. The automated test uses two simulated rows for 15 December 2026 with an identical publication timestamp. Reassign building 20 from group 47.1 to 1.1. At 19:55 the home and expanded views must change the next outage from 21:00 to 23:00 in the same minute. The slot at 21:00 must remain clear and the slot beginning at 23:00 must be marked as planned off.
3. Reject a missing house, a partial match for 20В or a board missing the new group. On restart or failure, there must be no current countdown until a complete verified update. Repeat while the schedule is paused and check for zero automatic network traffic.

4. Select all four angles under **Опції → Орієнтація**. At each angle check touch coordinates near all four edges. Relaunch and check the saved angle. Rotate four times from the footer and confirm the original angle is restored. Exit to check the reader’s original orientation.
5. Open all six settings tiles. Check **‹ Опції** and physical Back on the Sources page. Cancel a reset and verify the settings are unchanged. Confirm a reset on a test profile and verify default settings and saved accounts.


## v0.7.3 Outage schedule between refreshes

1. Set **Опції → Віджети → Графік відключень** to 60 minutes. Tap **Оновити**. For a copy accepted at 11:56 with a source time of 11:51, verify at 12:22 and 12:55 that the timeline and countdown still appear. Repeat at 30 minutes in the other orientation.
2. Disable Wi-Fi before the next refresh. Verify **План застарів**, a timestamp and the previous dated rows. Check the time pointer moves with partial updates. The countdown and any previously reported start and restoration estimate must be hidden. Restore Wi-Fi and tap **Оновити**. A successful response clears the warning.
3. Test a late copy and a recent copy with an older publication time. Neither can overwrite a newer plan. A missing group, an invalid timetable or an emergency notice must suppress the old timeline. Launch with no usable schedule and check that the reader displays no invented times.
4. Leave the reader on the outage screen during the network pause across midnight. Check the new date. Only a row already published for that date may appear. Confirm there are no additional Wi-Fi requests. Check the first successful morning refresh in both orientations.

## v0.7.4 EcoFlow RIVER 2 Max and key storage

1. Keep the same reader profile and install over v0.7.3 by replacing only the application. Check **Пристрої → EcoFlow** in both orientations. A saved login should show the correct region and **Ключі збережено**. Confirm that Ariston and Tapo still connect.
2. With a new test account, close PocketDash right after entering both keys, before the first response. Reopen it and confirm the same keys and region are available without another prompt. An offline or rejected station must never enable its AC controls.
3. With a simulated online RIVER returning 1006 and a working DELTA, check the limited read with a successful reply, an explicit refusal and a generic error. Expect **Лише перегляд**, **EcoFlow обмежив доступ** or **Показники недоступні**, respectively. Verify the DELTA reading is unaffected. Check that a refresh sends no PUT and later refreshes make only one readings request per online station.
4. Check the ten-minute timer, leaving the page and quiet hours. During a pause, the footer can perform one manual update. Check that a failed power preflight never triggers a secondary read or an AC command.
5. Cancel **Видалити ключі** and verify that the login survives restart. With a disposable test account, confirm deletion and check that the setup prompt returns after restart. With secure storage unavailable, verify **Ключі лише на цей сеанс** and no plaintext credential file.

## v0.7.5 RIVER app account

1. Keep the existing keys and open **Пристрої → EcoFlow**. After a RIVER reading error 1006, check **Вхід RIVER**. Cancel the confirmation and password entry separately. Neither action should issue a power request.
2. Enter the EcoFlow account details privately on the reader. Check the charge against the phone and verify that missing power values are dashes. Report only the short status and error number. Do not share account identifiers, passwords, tokens, serials or raw responses.
3. Restart the application in the same profile. Confirm the account returns and the DELTA card still works. Confirm the RIVER account cannot toggle AC. Exercise the network pause and manual update. Leave the page and verify that automatic station polling stops.
4. In local tests, use a mismatched serial, unavailable charge, a grouped list and an offline station. A failed reading must not make a cached sample appear fresh. Verify only one renewal after 401 and none after 403. Check that no new attempt occurs after a rejected renewal, even after restarting.
5. Confirm **Вийти з RIVER**. Verify that the DELTA connection and encrypted developer keys remain. Removing the Developer keys should also remove the RIVER app login.
