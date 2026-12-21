## EDUP-NHOE 0.19.5

**Seat diagrams are back, and the Gametrix JetPad joins the lineup.** On Windows and Linux/Proton, you can preview a seat and tune individual motors before choosing a connected device.

[Windows installer](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.19.5/EDUP-NHOE-Installer-0.19.5-win64.exe) · [Linux AppImage](https://github.com/Fenris159/EDUP-NHOE/releases/download/v0.19.5/EDUP-NHOE-Installer-0.19.5-x86_64.AppImage) · [Device coverage and setup](https://github.com/Fenris159/EDUP-NHOE/blob/v0.19.5/README.md#supported-devices)

### Seat setup and tuning

- Find **SRS ShakeKit** and **SRS U-Shake6** under **Haptic seats** again. You can also configure them under **Audio shakers**. Add a seat once and either tab will show the same settings.
- Open **Motor tuning**, choose **Ship**, **SRV** or **On foot**, then click a motor. Amber shows the seat pan and cyan shows the back. Check **ALL** to use the selected level in every activity.
- The SRS diagram keeps motor numbers stable when the sound card presents channels in a different order. Select a motor to see which playback channel drives it. If the same device reorders its named speakers, reselect it after **Refresh outputs** to keep your levels, assignments and effect filters.
- Custom wiring and older profiles that differ from the standard SRS layout show a playback channel grid. Switching shared playback preserves levels for matching SRS motor positions and clears unrelated channel settings.

### Experimental Gametrix JetPad support

Choose **Haptic seats → + Add output → Gametrix JetPad (SimShaker)**. Use USB mode and close other apps driving the pad. The eight motors have six controls. Each side of the seat pan moves as a pair, and the four back motors are independent. Use **Zone tuning** to adjust them.

We checked USB output in simulation. [Hardware feedback](https://github.com/Fenris159/EDUP-NHOE/issues/new/choose) is welcome, especially on motor placement and intensity. See the [JetPad setup guide](https://github.com/Fenris159/EDUP-NHOE/blob/v0.19.5/README.md#gametrix-jetpad) for connection and Linux permissions.

### Updating

Close Elite and its launcher. Update the installer, then choose **Installation → Update mod**. JetPad requires the 0.19.5 mod. To save tuning changes, click **Apply**, select the connected device if needed, and choose **Save outputs**.
