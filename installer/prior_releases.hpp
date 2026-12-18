#pragma once

#include <string_view>
#include <utility>

namespace nhoe {

// Published Windows and Linux/Proton release support files from 0.10.1-preview.1
// through 0.18.1, plus known Linux test builds. Manual-install upgrades
// can adopt these exact files when the new payload supplies a different version.
inline constexpr std::pair<std::string_view, std::string_view> prior_release_support[] = {
    {"ed-vr-haptics/ed-vr-haptics", "38c43c49cfc5f556253f02d489623ff39161e184c29418fc957f7f621c96fad0"},
    {"ed-vr-haptics/ed-vr-haptics", "c11a8f2fd5e452ab33b36dbb3d569318e1424b3ef5ed3927748d72f931b005f0"},
    {"ed-vr-haptics/ed-vr-haptics", "8eade5de763db7fed2f49bde276df3ac3375ce720474977de7fcb0d8bcf405a7"},
    {"ed-vr-haptics/ed-vr-haptics", "79858c3cb92435df7688994bd56e5d5d2c43c4dc311e43feb4b07b4914ee0fa7"},
    {"ed-vr-haptics/ed-vr-haptics", "854cf2db8215ee1e000af48d6ae9794626eeb7b70c814e30b53589532a5e1d3e"},
    {"ed-vr-haptics/ed-vr-haptics", "99bc69be9457ba855fe6a4a47fbacd37748ce2ebe6e489883562d75c8103268d"},
    {"ed-vr-haptics/ed-vr-haptics", "6dc1c06611dbfb88d2c0a401ae880c8d03179a75d570f91174024e71ab68971a"},
    {"ed-vr-haptics/ed-vr-haptics.exe", "6a1db7276dcc67d7593cb6ae085b9f3d2b7cbc6518899c24a11b84b4ea39f9d0"},
    {"ed-vr-haptics/ed-vr-haptics.exe", "ccffc8017c8103f35ecc7f7c8ec4a604e18535a0842bcfda9b3ed9e53d8e5220"},
    {"ed-vr-haptics/ed-vr-haptics.exe", "a44d6eb78e5f2981224a9f4d74ef4f7b77a920ce4332e9e16501ac5de33e96a6"},
    {"ed-vr-haptics/ed-vr-openxr.dll", "0e821ea9482d5a12058d11cd3c227ccaa4d6010558afea6eef32306fc2673636"},
    {"ed-vr-haptics/ed-vr-openxr.dll", "8e188bc6940985d9ad1ec9eff357a1cb24e64931f9e0fc9cc1e6f93740ff228f"},
    {"ed-vr-haptics/ed-vr-openxr.dll", "f4d2f1656874f353a6cb76da96fc8e1f1eaadd6e90ebe21a74d94ed8c1c42a08"},
    {"ed-vr-haptics/ed-vr-openxr.dll", "e027bd7f3b08caeb6eed09d4d179935a100abcaab6a8c3216e5663b376c543bc"},
    {"ed-vr-haptics/ed-vr-openxr.json", "4e0fde0094ab173fcf5393fce0bbfaef7b32c1982fa071620544518f0dbb6ce9"},
    {"ed-vr-haptics/launch-with-vr.sh", "02b0a366a1b1ea316bcdba44035c066b7de89429cce544cdf23b7ef11820eecc"},
    {"ed-vr-haptics/launch-with-vr.sh", "ed678ca3cec2f63e002a8ad30928ac8398f64ee34b39ce8a6a1c57760625ad72"},
    {"ed-vr-haptics/libed-vr-openxr.so", "231094798727f0df5d30e59e4337aa5aca7998aca11a12451415b999db2d6785"},
    {"ed-vr-haptics/libed-vr-openxr.so", "1e772cacda197694de5eaa82c9fff461eedb25a1e8d42cf417bc47f478949def"},
    {"ed-vr-haptics/libed-vr-openxr.so", "f684161463c2a31962f9791537994df7884c651a47d734fbfeb34c14c3bb445d"},
    {"ed-vr-haptics/libed-vr-openxr.so", "4f0226eed89990663d08cc161e1f48bb972ff64e3d9a2a90475bcc837d7cb18a"},
    {"ed-vr-haptics/libopenvr_api.so", "cb68c5788b0ddab32c0402e58820956a489ef6cb99ecf2e1fa997533ead54475"},
    {"ed-vr-haptics/openvr_api.dll", "bab8ac6ef64e68a9ca53315b0014d131088584b2efdfa6db511d67ec03cfcb4a"},
    {"ed-vr-haptics/resources/actions.json", "90841870983439f7cea0f7a2c8dc7206700ffbc1e5adc7a564cf3edeee6c48f3"},
    {"ed-vr-haptics/resources/bindings_generic.json", "001e53ec95bc8e8bdd22ad11cc8e728c35bf611ffabcbdc9310d3e951a3a10e7"},
    {"ed-vr-haptics/resources/bindings_knuckles.json", "78d9261f03d12b5dd95eedb56818b5ad210c6c50e719b32503f7a85599571239"},
    {"ed-vr-haptics/resources/bindings_oculus_touch.json", "ce9c16c6f8bb772d7552ea4d8522866cd53a683a724080870a3350468834afd0"},
    {"ed-vr-haptics/resources/bindings_vive_controller.json", "e0179a58014db74b65ea9c0dd061be6d80de567ea134527fe26edb8410c4dd73"},
    {"ed-vr-haptics/resources/haptics.vrmanifest", "453333d1bde01408cbe0543331d2369f0c722b78d0378b33b69b91a03da6818f"},
};

} // namespace nhoe
