; Formal Restore SDK shipping extension. The complete Qiewer installer remains
; in Qiewer_core.iss; this file adds only the exact Restore runtime authority.
#include "Qiewer_core.iss"

[Files]
#ifexist "..\_deps\restore-sdk-runtime\restore_sdk.dll"
Source: "..\_deps\restore-sdk-runtime\restore_sdk.dll"; DestDir: "{app}"; DestName: "restore_sdk.dll"; Flags: ignoreversion
#else
#error Qiewer Auto Optimize requires the formal restore_sdk.dll runtime. Run build_release.bat.
#endif
#ifexist "..\_deps\restore-sdk-runtime\restore_runtime_manifest.txt"
Source: "..\_deps\restore-sdk-runtime\restore_runtime_manifest.txt"; DestDir: "{app}"; DestName: "restore_runtime_manifest.txt"; Flags: ignoreversion
#else
#error Qiewer Auto Optimize requires restore_runtime_manifest.txt. Run build_release.bat.
#endif
#ifexist "..\_deps\restore-sdk-runtime\haarcascades\haarcascade_frontalface_alt2.xml"
Source: "..\_deps\restore-sdk-runtime\haarcascades\haarcascade_frontalface_alt2.xml"; DestDir: "{app}\haarcascades"; DestName: "haarcascade_frontalface_alt2.xml"; Flags: ignoreversion
#else
#error Qiewer Auto Optimize requires the formal Restore face cascade.
#endif
#ifexist "..\_deps\restore-sdk-runtime\haarcascades\haarcascade_eye.xml"
Source: "..\_deps\restore-sdk-runtime\haarcascades\haarcascade_eye.xml"; DestDir: "{app}\haarcascades"; DestName: "haarcascade_eye.xml"; Flags: ignoreversion
#else
#error Qiewer Auto Optimize requires the formal Restore eye cascade.
#endif
