# Plant Pet

A daily plant-watering virtual pet mini-game for the Flipper Zero, written in C.

## Features

- **Daily Care Loop:** Water your virtual plant regularly and monitor its hydration and growth status.
- **Persistent Progress:** Saves your plant's state to the Flipper Zero SD card between sessions.
- **Native Performance:** Written in C using the Flipper Zero SDK (`uFBT`).

## Download

1. Go to the [Releases](https://github.com/idil-iyeyo/PlantPet/releases/tag/v1.0.0) page.
2. Under **Assets**, download the latest `plant_pet.fap` file.

> **Firmware Compatibility:** Ensure your Flipper Zero firmware (such as Momentum) matches the SDK API version used to compile the release binary. If you encounter an API version mismatch error on launch, update your firmware or compile the `.fap` from source.

## Installation

### Option 1: qFlipper or Flipper Mobile App

1. Connect your Flipper Zero to your computer via USB using **qFlipper**, or connect via Bluetooth using the **Flipper Mobile App**.
2. Open the **File Manager** and navigate to:
   ```text
   SD Card/apps/Games/
   ```
3. Upload `plant_pet.fap` into the `Games` folder.
4. On your Flipper Zero, navigate to **Apps > Games > Plant Pet**.

### Option 2: Direct microSD Card Transfer

1. Remove the microSD card from your Flipper Zero and insert it into your computer.
2. Copy `plant_pet.fap` into `/apps/Games/`.
3. Reinsert the microSD card into your Flipper Zero and launch **Apps > Games > Plant Pet**.

## Controls

| Button | Action |
| :--- | :--- |
| **OK** | Water plant / Confirm |
| **Left / Right** | Navigate options |
| **Back** | Save and exit |

## Building from Source

1. Install **uFBT** (micro Flipper Build Tool):
   ```bash
   pip install ufbt
   ```
2. Update the uFBT SDK to match your target firmware (for example, Momentum):
   ```bash
   ufbt update --index-url=https://up.momentum-fw.dev/firmware/directory.json
   ```
3. Clone the repository and compile the application:
   ```bash
   git clone https://github.com/YOUR-USERNAME/plant_pet.git
   cd plant_pet
   ufbt
   ```
4. Locate the compiled `plant_pet.fap` inside the `dist/` directory, or build and run it directly on a USB-connected Flipper Zero:
   ```bash
   ufbt launch
   ```

## License

This project is licensed under the MIT License.
