## EDUP-NHOE 0.18.2

### EDUP Next compatibility on Windows

If vibration stopped after you installed **EDUP Next**, update NHOE to 0.18.2. Earlier versions could stop during startup before detecting your controller because EDUP Next forwards vibration through its own XInput DLL.

### How to update

Close Elite, run the 0.18.2 Windows installer and choose **Update mod**. Leave EDUP Next’s `XINPUT9_1_0.dll` in place. You can keep your controller selection, tuning and Steam Input settings.

NHOE now recognizes signed CharacterEcho releases through the loader’s identity and vibration function. Future EDUP Next builds can work without a matching NHOE update as long as those checks still pass. Unknown wrappers remain blocked.

### Checking your setup

After launching Elite, open **Controller → Open device logs** in the installer. In the newest session folder, look for `xinput_provider=edup-next` in `controller-routing.log`. If vibration is still missing, [share feedback](https://github.com/Fenris159/EDUP-NHOE/issues/new/choose) with that log, `restoration-status.json`, your EDUP Next version and controller model.

We verified the signatures and loader identifiers of Alpha 1–6 and tested vibration routing in a simulated game. Feedback from live play with both mods is welcome.
