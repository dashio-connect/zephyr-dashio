# Getting Started with Zephyr-DashIO: A Friendly Guide

## Chapter 1: What is DashIO and Why Should You Care?

So you've got an embedded device running Zephyr RTOS, and you want to build a slick dashboard to control it. Maybe you want sliders, buttons, dials, charts - the works. You could build a mobile app from scratch, learn web development, deal with Bluetooth protocols... or you could use DashIO.

DashIO is a library that lets you build interactive dashboards for embedded devices without touching a single line of mobile app code. It handles the boring stuff - the protocol, the message passing, the UI widgets - so you can focus on making your device do cool things.

Think of it like this: DashIO is the bridge between your Zephyr application and a beautiful mobile interface. You declare what controls you want, handle their events, and boom - you've got a professional dashboard.

## Chapter 2: Get the free App

* For the big picture on **DashIO**, take a look at our website: [dashio.io](https://dashio.io)

* Create an account on [dash.dashio.io](https://dashio.io/account-create/) (Optional; required to use the DashioMQTT Server. BLE and TCP connections are free.)

* Get the App:

|                                                                                           Apple                                                                                            |                                                                                                     Android                                                                                                      |
| :----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------: | :--------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------: |
| [<img src=https://raw.githubusercontent.com/dashio-connect/python-dashio/master/Documents/download-on-the-app-store.svg width=200>](<https://apps.apple.com/us/app/dash-iot/id1574116689>) | [<img src=https://raw.githubusercontent.com/dashio-connect/python-dashio/master/Documents/Google_Play_Store_badge_EN.svg width=223>](<https://play.google.com/store/apps/details?id=com.dashio.dashiodashboard>) |

## Discord Community

Be a part of the DashIO community by joining our [Discord Server](https://discord.gg/fqvhNV3GQB)

## Chapter 3: Configuration - Setting Up Your Build

Before you write a single line of code, you need to configure DashIO for your project. Zephyr uses Kconfig for configuration, and DashIO has a lot of options. Don't panic - most have sensible defaults.

### The Bare Minimum

To enable DashIO in your `prj.conf`:

```KConfig
CONFIG_DASHIO=y
```

That's it. You now have DashIO, basic controls, and all the dependencies automatically configured (NVS, Flash, Settings, ZBUS, HWINFO). Magic!

### Choosing Your Connectivity

DashIO supports three connection types: BLE, TCP, and MQTT. You can enable multiple connection types simultaneously. Your device will be accessible via BLE *and* TCP *and* MQTT. Pretty cool. Choose based on your use case:

**BLE (Bluetooth Low Energy)** - Enabled by default

* Great for: Short-range, mobile apps, low power
* Range: ~10-50 meters
* No network needed

```KConfig
CONFIG_DASHIO_BLE=y
CONFIG_DASHIO_BLE_MAX_CLIENTS=2  # How many phones can connect at once?
```

**TCP (Local Network)** - For WiFi/Ethernet devices

* Great for: Local dashboards, home automation, fast data
* Range: Your WiFi/LAN
* Requires network

```KConfig
CONFIG_DASHIO_TCP=y
CONFIG_DASHIO_WIFI=y  # Or CONFIG_DASHIO_ETHERNET=y
CONFIG_DASHIO_TCP_PORT=5650
CONFIG_DASHIO_TCP_MAX_CLIENTS=2
```

**MQTT (Cloud Connected)** - For remote access

* Great for: Internet control, remote monitoring, data logging
* Range: Anywhere with internet
* Requires DashIO cloud account

```KConfig
CONFIG_DASHIO_MQTT=y
CONFIG_DASHIO_WIFI=y
CONFIG_DASHIO_DASH_USERNAME="your_username"
CONFIG_DASHIO_DASH_PASSWORD="your_password"
```

### Memory and Performance Tuning

DashIO allocates memory for controls, messages, and connections. Tune these if you're memory-constrained:

```KConfig
# How many controls (buttons, sliders, etc.)?
CONFIG_DASHIO_MAX_NUMBER_CONTROLS=30  # Default: 30

# Message buffer size
CONFIG_DASHIO_MAX_TX_MESSAGE_LENGTH=1024  # Default: 1024 bytes

# Thread stack sizes
CONFIG_DASHIO_DCM_STACK_SIZE=3072  # Connection manager
CONFIG_DASHIO_BLE_STACK_SIZE=2048  # BLE thread
CONFIG_DASHIO_TCP_RX_STACK_SIZE=2048  # TCP receive
CONFIG_DASHIO_TCP_TX_STACK_SIZE=2048  # TCP transmit
```

If you only have 10 controls, set `MAX_NUMBER_CONTROLS=10` and save memory. If you don't use controls with long messages formats (sliders, time graphs, tables), reduce `MAX_TX_MESSAGE_LENGTH` to 512 or 256.

### Charts and Tables

Charts and tables are optional - they use extra memory. Enable them only if you need them:

```KConfig
CONFIG_DASHIO_CHART=y
CONFIG_DASHIO_CHART_COUNT=1  # How many chart controls?
CONFIG_DASHIO_MAX_NUMBER_CHART_LINES=4  # Lines per chart
CONFIG_DASHIO_MAX_NUMBER_CHART_DATA_POINTS=10  # Points per line

CONFIG_DASHIO_TABLE=y
CONFIG_DASHIO_TABLE_COUNT=1  # How many table controls?
CONFIG_DASHIO_MAX_NUMBER_TABLE_ROWS=10  # Rows per table
CONFIG_DASHIO_MAX_NUMBER_TABLE_ROW_ITEMS=3  # Columns per table
```

Be realistic. If your chart has 3 lines with 20 points each, configure exactly that. Don't allocate for 10 lines if you'll never use them.

### Configuration Files (Layouts)

Here's where DashIO gets interesting. You design your UI layout in the DashIO mobile app - drag buttons here, sliders there, arrange charts just so. When you're happy, the app generates a `.c64` configuration file and sends it to your device.

These config files are layout definitions for different screen types:

```KConfig
# Phone (1 column) - config_1.c64
CONFIG_DASHIO_CFG_FILE_COLUMN_1=y

# Foldable phone (2 columns) - config_2.c64
CONFIG_DASHIO_CFG_FILE_COLUMN_2=n

# Tablet (3 columns) - config_3.c64
CONFIG_DASHIO_CFG_FILE_COLUMN_3=n
```

The workflow is beautiful:

1. Write your code with all your controls
2. Open the DashIO app, connect to your device
3. Design the layout - the app knows about all your controls
4. Save the layout - it generates a `.c64` file and sends it to your device
5. The device stores it and uses it automatically

**Most projects only need CONFIG_DASHIO_CFG_FILE_COLUMN_1=y** for phone support. Enable column 2 or 3 only if your users have foldables or tablets. Each layout you enable costs storage space.

Each layout carries its own revision number (`cfgRev`), which the device reports in WHO. The app fetches the layout again whenever it changes, so increase `cfgRev` each time you change a layout. The build reads it from the `.c64` file; the old `CONFIG_DASHIO_CFG_COLUMN_N_LAYOUT_REVISION` options are no longer used.

### WiFi Configuration

If you're using WiFi, you have two options:

**Compile-time credentials** (simple, works for development):

```KConfig
CONFIG_DASHIO_WIFI=y
# In your network config:
CONFIG_WIFI_CREDENTIALS=y
CONFIG_WIFI_CREDENTIALS_SSID="YourNetwork"
CONFIG_WIFI_CREDENTIALS_PSK="YourPassword"
```

**Runtime provisioning** (the right way for products):

```KConfig
CONFIG_DASHIO_WIFI=y
CONFIG_DASHIO_APP_SET_WIFI=y  # Enable app provisioning
CONFIG_DASHIO_SECURE_STORAGE=y  # Store securely
```

With `APP_SET_WIFI` enabled, users provision WiFi through the DashIO app. No hardcoded credentials, no recompiling for different networks. Your customer unboxes the device, connects via BLE, enters their WiFi details through the app, and they're online. Professional.

### MQTT Credentials

Same story for DashIO server access:

**Compile-time** (development only):

```KConfig
CONFIG_DASHIO_MQTT=y
CONFIG_DASHIO_DASH_USERNAME="your_username"
CONFIG_DASHIO_DASH_PASSWORD="your_password"
```

**Runtime provisioning** (for real deployments):

```KConfig
CONFIG_DASHIO_MQTT=y
CONFIG_DASHIO_APP_SET_DASH_LOGIN=y  # Enable app provisioning
CONFIG_DASHIO_SECURE_STORAGE=y  # Mandatory for credentials
```

Users enter their DashIO account credentials through the app. The device stores them securely and uses them to connect to the MQTT server. Each user gets their own secure connection to the cloud.

### Custom Provisioning

DashIO's provisioning system isn't limited to WiFi and MQTT. You can define your own provisioning requirements. Need to provision API keys? Device-specific calibration values? Installation location? The app supports custom provisioning fields that you define.

This makes DashIO perfect for products. Your installer uses the app to provision everything the device needs - network, credentials, site-specific settings - all in one smooth workflow.

### Security and Credentials

DashIO can store sensitive data securely using PSA Crypto:

```KConfig
CONFIG_DASHIO_SECURE_STORAGE=y
```

This enables encryption for:

* WiFi credentials
* MQTT usernames/passwords
* Any other sensitive data

If you enable `APP_SET_WIFI` or `APP_SET_DASH_LOGIN`, secure storage is automatically enabled.

### BLE Security

BLE is open by default: anyone nearby can connect with the app. To require the app to authenticate first, and to encrypt the WiFi and Dash credentials sent over BLE, enable DashIO's BLE session security (compatible with DashIO's other libraries):

```KConfig
CONFIG_DASHIO_BLE_SECURITY=y      # S1: a key exchange with the built-in key
CONFIG_DASHIO_BLE_SECURITY_S2=y   # S2: per-device keys from the Dash server (needs MQTT)
```

Only enable S2 once the Dash app supports it. See [docs/ble_security.md](docs/ble_security.md) for how it works and what it costs.

### Advanced Features

**Storage Manager** - Store time-series data in NVS:

```KConfig
CONFIG_DASHIO_STORAGE_MANAGER=y
CONFIG_DASHIO_DSM_PARTITION_LABEL="DSM_DATA"
CONFIG_DASHIO_DSM_STACK_SIZE=3072
```

**Remote Reset** - Let the app reset your device:

```KConfig
CONFIG_DASHIO_APP_RESET=y
```

**Dynamic Device Name** - Let the app rename your device:

```KConfig
CONFIG_DASHIO_APP_SET_NAME=y
```

### Logging Levels

DashIO has fine-grained logging. During development, crank it up. In production, turn it down:

```KConfig
CONFIG_DASHIO_LOG_LEVEL=3  # 0=OFF, 1=ERROR, 2=WARN, 3=INFO, 4=DEBUG
CONFIG_DASHIO_BLE_LOG_LEVEL=3
CONFIG_DASHIO_TCP_LOG_LEVEL=3
CONFIG_DASHIO_MQTT_LOG_LEVEL=3
CONFIG_DASHIO_NETWORK_LOG_LEVEL=2
```

Start with INFO (3) while developing. Drop to ERROR (1) or OFF (0) in production to save memory and CPU cycles.

### A Real-World Example

Here's a complete configuration for a production WiFi device with BLE provisioning:

```KConfig
# Enable DashIO
CONFIG_DASHIO=y

# Connectivity
CONFIG_DASHIO_BLE=y
CONFIG_DASHIO_BLE_MAX_CLIENTS=1  # For provisioning only
CONFIG_DASHIO_WIFI=y
CONFIG_DASHIO_TCP=y
CONFIG_DASHIO_TCP_MAX_CLIENTS=2
CONFIG_DASHIO_MQTT=y

# Provisioning (no hardcoded credentials!)
CONFIG_DASHIO_APP_SET_WIFI=y
CONFIG_DASHIO_APP_SET_DASH_LOGIN=y
CONFIG_DASHIO_SECURE_STORAGE=y

# Controls
CONFIG_DASHIO_MAX_NUMBER_CONTROLS=15
CONFIG_DASHIO_CHART=y
CONFIG_DASHIO_CHART_COUNT=1
CONFIG_DASHIO_MAX_NUMBER_CHART_LINES=3
CONFIG_DASHIO_MAX_NUMBER_CHART_DATA_POINTS=20

# Logging (production - errors only)
CONFIG_DASHIO_LOG_LEVEL=1
CONFIG_DASHIO_BLE_LOG_LEVEL=1
CONFIG_DASHIO_TCP_LOG_LEVEL=1
CONFIG_DASHIO_MQTT_LOG_LEVEL=1

# UI Layout (phone support only)
CONFIG_DASHIO_CFG_FILE_COLUMN_1=y
```

This configuration gives you:

* BLE for provisioning and local control
* TCP for fast local network access
* MQTT for remote monitoring anywhere
* App-based WiFi and MQTT credential provisioning
* Secure credential storage
* 15 controls with one 3-line chart
* Minimal logging for production

The user experience:

1. Unbox device (no WiFi credentials hardcoded)
2. Connect via BLE using the DashIO app
3. Provision WiFi credentials through the app
4. Provision DashIO account credentials
5. Design the UI layout in the app (generates config_1.c64)
6. Device connects to local network and MQTT cloud
7. Control locally via TCP or remotely via MQTT
8. Professional, polished, production-ready

### The Golden Rule of Configuration

**Configure for what you actually use, not what you might need someday.**

Every feature costs memory. Every unused control wastes RAM. Every extra chart line is wasted bytes. Be honest about your requirements. You can always reconfigure and rebuild.

> **API reference:** [docs/api.md](docs/api.md) covers starting the library, controls, handlers (and which thread they run on), and the events the library publishes for your application: connections, network, the Dash server's clock, and changes made from the Dash app.

## Chapter 3: The Basics - Your First DashIO Application

Let's start simple. Every DashIO application begins with initialization:

```c
#include <dashio.h>

int main(void)
{
    dashio_init("ESPDev", "Dash Test");

    // Your app code here

    while (1) {
        k_sleep(K_SECONDS(1));
    }
    return 0;
}
```

That `dashio_init()` call does two things:

1. Sets your device name ("ESPDev")
2. Sets your application name ("Dash Test")

These names appear in the DashIO mobile app, so make them meaningful. "MyDevice" is boring. "WeatherStation" or "RobotArm" tells a story.

## Chapter 3: Controls - The Building Blocks

DashIO gives you a toolkit of controls. Each control has an ID (like "SLDR" or "BTN1") that you use to reference it. Think of the ID as the control's nickname - short, unique, and memorable.

### Sliders: The Bread and Butter

Sliders are everywhere in IoT. Temperature setpoints, volume controls, brightness - sliders just make sense.

```c
float slider_value = 0;

// Initialize the slider with a starting value
dashio_init_slider("SLDR", slider_value);

// When the user moves the slider, this handler fires
void slider_handler(const dashio_rx_msg_t *rx_message)
{
    slider_value = rx_message->control_data.rx_float_value;

    // Echo it back to keep the UI in sync
    dashio_send_slider("SLDR", slider_value);
}

// Register the handler
dashio_register_handler(DASHIO_CONTROL_SLIDER, "SLDR", &slider_handler);
```

Notice the pattern? **Initialize, handle, respond**. This is the DashIO way.

### Buttons: Click and React

Buttons are simple - they're either on or off, and they trigger actions:

```c
dashio_init_button("UP_BTN", DASHIO_BUTTON_ON);

void up_button_handler(const dashio_rx_msg_t *rx_message)
{
    // Do something when the button is pressed
    if (slider_bar1_value < SLIDER_BAR_MAX) {
        slider_bar1_value += 1.0f;
        dashio_send_single_bar("SLDR", slider_bar1_value);
    }
}

dashio_register_handler(DASHIO_CONTROL_BUTTON, "UP_BTN", &up_button_handler);
```

Buttons don't need to send their state back - they're momentary. Press, trigger, done.

### Knobs and Dials: The Cool Kids

Knobs are interactive (you turn them), dials are display-only (they show values). Sometimes you want both:

```c
float knob_value = 0;
float dial_value = 0;

dashio_init_knob("KNB", knob_value);
dashio_init_dial("DIAL1", dial_value);

void knob_event_handler(const dashio_rx_msg_t *rx_message)
{
    knob_value = rx_message->control_data.rx_float_value;

    // Mirror the knob value to a dial
    dial_value = knob_value;
    dashio_send_dial("DIAL1", dial_value);
    dashio_send_knob("KNB", knob_value);
}
```

Pro tip: `knob_dial` combines both in one control. Use it for things like volume controls where you want both input and feedback.

## Chapter 5: Text - Talking to Your Users

Text boxes are more interesting than they sound. You can receive text input and display messages:

```c
char text_box_text[256] = "Hello";

dashio_init_text_box("TXT1", text_box_text, DASHIO_COLOR_WHITE);

void text_event_handler(const dashio_rx_msg_t *rx_message)
{
    snprintf(text_box_text, sizeof(text_box_text), "%s",
             rx_message->control_data.text);

    printk("User typed: %s\n", text_box_text);

    // Echo it back with a color
    dashio_send_text_box("TXT1", text_box_text, DASHIO_COLOR_WHITE);
}
```

Colors matter. They provide visual feedback. Red for errors, green for success, white for neutral info.

## Chapter 6: Selectors - Multiple Choice Made Easy

Selectors are like drop-down menus or radio buttons. Perfect for modes, options, or states:

```c
uint8_t selector_pos = 0;

dashio_init_selector_position("SLCTR1", selector_pos);

void selector_event_handler(const dashio_rx_msg_t *rx_message)
{
    selector_pos = rx_message->control_data.rx_int_value;

    // Do something based on the selection
    switch(selector_pos) {
        case 0: // Mode 1
            break;
        case 1: // Mode 2
            break;
        case 2: // Mode 3
            break;
    }

    dashio_send_selector_position("SLCTR1", selector_pos);
}
```

## Chapter 7: Bar Controls - Progress and Levels

Bars show progress, levels, or any value you want to visualize. There are single bars and double bars:

```c
float bar_value = 0;

dashio_init_single_bar("SLDR", bar_value);
dashio_send_single_bar("SLDR", bar_value);

// Double bars show two values (like min/max or temperature range)
float bar1_value = 0;
float bar2_value = 0;

dashio_init_double_bar("SLDR_DBL", bar1_value, bar2_value);
dashio_send_double_bar("SLDR_DBL", bar1_value, bar2_value);
```

Double bars are great for showing ranges or comparing two related values.

## Chapter 8: Tables - Organizing Data

Tables are for when you need to display structured data. Rows, columns, labels - the whole spreadsheet vibe:

```c
dashio_table_control_t table_tc1;

dashio_table_init(&table_tc1, "TC1", 2);  // 2 columns

// Add a row with a label and units
int row_indx = dashio_table_add_row(&table_tc1, "Temperature", "°C");
dashio_table_add_data(&table_tc1, row_indx, 0, "25.5");
dashio_table_add_data(&table_tc1, row_indx, 1, "Normal");

// You can add different data types
row_indx = dashio_table_add_row(&table_tc1, "Voltage", "V");
dashio_table_add_data_float(&table_tc1, row_indx, 0, 3.14159f);
dashio_table_add_data_int(&table_tc1, row_indx, 1, 42);
```

Tables handle strings, floats, and integers. Mix and match as needed. Empty cells are fine too - just don't add data for that cell.

## Chapter 9: Charts - Visualizing Trends

Charts turn numbers into pictures. DashIO supports three chart types:

```c
dashio_chart_control_t chart_gp1;
float line1_data[] = {3.14f, 1.414f, 2.718f, 1.618f};
float line2_data[] = {-2.456f, 0.125f, 1.356f, 3.5678f};

dashio_chart_init(&chart_gp1, "GP1");

// Peak bar - shows peaks and valleys
dashio_chart_add_line(&chart_gp1, "LN1", "Peak Bar",
                      DASHIO_CHART_LINE_TYPE_PEAKBAR,
                      DASHIO_COLOR_BLUE_VIOLET, 'R');

// Regular line chart
dashio_chart_add_line(&chart_gp1, "LN2", "Temperature",
                      DASHIO_CHART_LINE_TYPE_LINE,
                      DASHIO_COLOR_DARK_GOLDEN_ROD, 'R');

// Bar chart
dashio_chart_add_line(&chart_gp1, "LN3", "Values",
                      DASHIO_CHART_LINE_TYPE_BAR,
                      DASHIO_COLOR_LEMON_CHIFFON, 'R');

// Add the data
dashio_chart_add_data(&chart_gp1, "LN1", line1_data, 4);
dashio_chart_add_data(&chart_gp1, "LN2", line2_data, 4);
```

Each line gets an ID, a label, a type, a color, and an axis ('R' for right, 'L' for left). Choose colors that contrast well.

## Chapter 10: The Event Loop - Tying It All Together

Your main loop is simple - DashIO handles the heavy lifting:

```c
int main(void)
{
    // Initialize everything
    dashio_init("MyDevice", "MyApp");

    // Set up controls
    dashio_init_slider("SLDR", 0);
    dashio_init_button("BTN", DASHIO_BUTTON_ON);

    // Register handlers
    dashio_register_handler(DASHIO_CONTROL_SLIDER, "SLDR", &slider_handler);
    dashio_register_handler(DASHIO_CONTROL_BUTTON, "BTN", &button_handler);

    // Your main loop
    while (1) {
        k_sleep(K_SECONDS(1));

        // Update displays, check sensors, do your thing
    }

    return 0;
}
```

The key insight: **DashIO is event-driven**. You don't poll controls - you react to them. Register handlers, let DashIO call them when something happens.

## Chapter 11: Storage Manager - Persistent Time Series Data

Here's where DashIO gets really powerful. You've got charts, but what about historical data? What if you want to log events or track GPS coordinates over time? That's where the DashIO Storage Manager (DSM) comes in.

### What is the DSM?

The DSM uses a dedicated NVS (Non-Volatile Storage) partition to persistently store time-series data in a ring buffer. Think of it as a circular data recorder that never runs out of space - when it fills up, it overwrites the oldest data.
The DSM supports three advanced controls:

TimeGraph - Time-series charts with historical data
EventLog - Timestamped event logging
Map - GPS track recording

### Enabling the DSM
First, configure it:

```KConfig
CONFIG_DASHIO_STORAGE_MANAGER=y
CONFIG_DASHIO_DSM_PARTITION_LABEL="DSM_DATA"
CONFIG_DASHIO_DSM_STACK_SIZE=3072
CONFIG_DASHIO_DSM_LOG_LEVEL=3  # For debugging
```

The DSM needs its own NVS partition. In your device tree or partition configuration, create a partition labeled DSM_DATA. The size determines how much historical data you can store.

### The Ring Buffer Concept

A ring buffer is brilliant for embedded devices:

* Fixed size - You allocate once, no dynamic growth
* No cleanup needed - Old data automatically overwrites
* Perfect for time-series - Natural fit for continuous data logging
* Power-safe - NVS handles flash wear leveling

Imagine a circular tape recorder. Write data, write data, write data... eventually you loop back to the beginning and overwrite the oldest recordings. You always have the most recent N hours/days/weeks of data.

### TimeGraph Control

TimeGraphs are like charts, but with persistent storage and automatic time handling:

```c
// Initialize a TimeGraph
dashio_timegraph_init("TG1", "Temperature History");

// Add a line to track temperature
dashio_timegraph_add_line("TG1", "TEMP", "Room Temp",
                          DASHIO_COLOR_BLUE, 'L');

// Log data points with timestamps
float temperature = read_temperature();
dashio_timegraph_add_data("TG1", "TEMP", temperature);
```

The DSM automatically timestamps each data point and stores it to flash. The app can request historical data, zoom in/out, and scroll through time. Your device doesn't need to keep everything in RAM - the DSM streams it from flash as needed.
Use TimeGraphs for:

* Temperature/humidity over time
* Power consumption monitoring
* Sensor trends (pressure, light, motion)
* Any measurement that changes over time

### EventLog Control

EventLogs record timestamped text entries - perfect for debugging or audit trails:

```c
// Initialize an event log
dashio_eventlog_init("LOG1", "System Events");

// Log events
dashio_eventlog_add("LOG1", "System started", DASHIO_COLOR_GREEN);
dashio_eventlog_add("LOG1", "WiFi connected", DASHIO_COLOR_BLUE);
dashio_eventlog_add("LOG1", "Sensor error", DASHIO_COLOR_RED);
dashio_eventlog_add("LOG1", "Data uploaded", DASHIO_COLOR_GREEN);
```

Each entry gets an automatic timestamp. The app displays them chronologically, with color coding for visual scanning. Users can scroll through the entire history stored in the DSM.

#### Use EventLogs for

* System diagnostics
* Error tracking
* State change recording
* User action history
* Maintenance logs

### Map Control

Maps record GPS tracks - latitude/longitude pairs with timestamps:

```c
// Initialize a map
dashio_map_init("MAP1", "Delivery Route");

// Record GPS positions
float lat = get_gps_latitude();
float lon = get_gps_longitude();
dashio_map_add_location("MAP1", lat, lon);
```

The DSM stores the entire track. The app renders it on a map, showing the path over time. Zoom in to see details, zoom out for the big picture.

#### Use Maps for

* Vehicle tracking
* Drone flight paths
* Delivery routes
* Asset movement
* Wildlife tracking

## Chapter 12: Patterns and Best Practices

### The Echo Pattern

Always echo values back to keep the UI in sync:

```c
void handler(const dashio_rx_msg_t *rx_message)
{
    value = rx_message->control_data.rx_float_value;
    dashio_send_slider("ID", value);  // Echo it back
}
```

### The Mirror Pattern

Link controls together for richer interactions:

```c
void slider_handler(const dashio_rx_msg_t *rx_message)
{
    slider_value = rx_message->control_data.rx_float_value;

    // Mirror to other controls
    dashio_send_knob("KNB", slider_value);
    dashio_send_dial("DIAL", slider_value);
}
```

### The Bounds Check Pattern

Always validate inputs:

```c
void up_button_handler(const dashio_rx_msg_t *rx_message)
{
    if (value < MAX) {  // Check bounds first
        value += 1.0f;
        dashio_send_bar("BAR", value);
    }
}
```

### The Meaningful ID Pattern

Use descriptive IDs. "SLDR1", "SLDR2", "SLDR3" is lazy. Try "TEMP_SLDR", "SPEED_SLDR", "BRIGHT_SLDR" instead.

## Chapter 13: Common Gotchas

**Gotcha #1: Forgetting to register handlers**
Initialized a control but nothing happens? You probably forgot to register the handler:

```c
dashio_register_handler(DASHIO_CONTROL_BUTTON, "BTN", &my_handler);
```

**Gotcha #2: Mismatched IDs**
The ID in `init`, `register_handler`, and `send` must match exactly. "SLDR" ≠ "Sldr" ≠ "sldr".

**Gotcha #3: Buffer overflow on text**
Always use `snprintf` with a size limit for text handling:

```c
snprintf(text_box_text, sizeof(text_box_text), "%s",
         rx_message->control_data.text);
```

**Gotcha #4: Forgetting the main loop**
Your main loop needs to keep running. DashIO isn't magic - it needs your application to stay alive:

```c
while (1) {
    k_sleep(K_SECONDS(1));
}
```

## Chapter 14: Where to Go From Here

You now know the fundamentals of DashIO:

* Initialize controls with `dashio_init_*`
* Handle events with callback functions
* Send updates with `dashio_send_*`
* Register handlers with `dashio_register_handler`

Start simple. A button and a slider. Then add a dial. Then a chart. Build complexity gradually. Each control you add teaches you something new.

The beauty of DashIO is that it scales. The same patterns work whether you're building a simple LED controller or a complex industrial monitoring system.

Now go build something awesome. Your embedded device deserves a great interface.

---

*Remember: The best dashboards are simple, responsive, and intuitive. Don't clutter the UI. Every control should have a purpose. And always, always echo your values back.*
