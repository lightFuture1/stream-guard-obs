Unicode true
!include MUI2.nsh
!include FileFunc.nsh
!include LogicLib.nsh
!include x64.nsh
!include Sections.nsh
!include StrFunc.nsh
!include version.nsh
${StrStr}
${UnStrStr}
!define SG_STAGE "stage-${SG_VERSION}\stream-guard"

Name "Stream Guard for OBS"
!ifdef SG_SIGNED_RELEASE
    !ifndef SG_SIGNTOOL
        !error "Signed releases must be built using sign-release.ps1"
    !endif
    OutFile "..\dist\StreamGuard-OBS-${SG_VERSION}-Setup.exe"
    !uninstfinalize '"${SG_SIGNTOOL}" sign /sha1 ${SG_SIGN_CERT} /fd SHA256 /tr "${SG_TIMESTAMP}" /td SHA256 "%1"' = 0
!else
    OutFile "..\dist\StreamGuard-OBS-${SG_VERSION}-UNSIGNED-TEST-Setup.exe"
!endif
InstallDir "$APPDATA\obs-studio\plugins\stream-guard"
RequestExecutionLevel admin
SetCompressor zlib
VIProductVersion "${SG_VERSION_NUM}"
VIAddVersionKey "ProductName" "Stream Guard for OBS"
VIAddVersionKey "FileDescription" "Local speech moderation filter for OBS Studio x64"
VIAddVersionKey "FileVersion" "${SG_VERSION}"
VIAddVersionKey "LegalCopyright" "Stream Guard contributors; GPL-2.0-or-later"

!define MUI_ABORTWARNING
!ifdef SG_SIGNED_RELEASE
    !define MUI_WELCOMEPAGE_TEXT "Установка фильтра Stream Guard для OBS Studio ${SG_MIN_OBS}+ x64.$\r$\n$\r$\nПлагин появится в списке аудиофильтров. Его можно добавить к микрофону, Desktop Audio или другому источнику. Python и виртуальный кабель не нужны.$\r$\n$\r$\nПосле подключения сделай локальную запись. Звук задерживается на 3–5 с; для синхронизации нужна такая же задержка видео."
!else
    !define MUI_WELCOMEPAGE_TEXT "ТЕСТОВАЯ НЕПОДПИСАННАЯ СБОРКА ${SG_VERSION}.$\r$\n$\r$\nОна добавляет аудиофильтр для OBS Studio ${SG_MIN_OBS}+ x64. Модели входят в установщик; Python и виртуальный кабель не нужны.$\r$\n$\r$\nSmart App Control может блокировать EXE и DLL. Эта сборка не решает вопрос доверенной подписи.$\r$\n$\r$\nПроверь локальную запись до эфира. Аудио задерживается на 3–5 секунд."
!endif
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "${SG_STAGE}\data\licenses\OBS-GPL-2.0.txt"
!insertmacro MUI_PAGE_COMPONENTS
!define MUI_DIRECTORYPAGE_TEXT_TOP "Обычная установка: оставь папку по умолчанию. Portable OBS: выбери plugins\stream-guard внутри папки OBS. Имя конечной папки должно быть stream-guard."
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_SHOWREADME "$INSTDIR\data\START-HERE.txt"
!define MUI_FINISHPAGE_SHOWREADME_TEXT "Открыть короткую инструкцию"
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "Russian"
!insertmacro MUI_LANGUAGE "English"

Function .onInit
    ${IfNot} ${RunningX64}
        MessageBox MB_ICONSTOP "Нужна 64-разрядная Windows и OBS x64."
        Abort
    ${EndIf}
    SetShellVarContext all
    StrCpy $INSTDIR "$APPDATA\obs-studio\plugins\stream-guard"
    SetRegView 64
    nsExec::ExecToStack '"$SYSDIR\tasklist.exe" /FI "IMAGENAME eq obs64.exe" /NH'
    Pop $0
    Pop $1
    ${StrStr} $2 $1 "obs64.exe"
    StrCmp $2 "" closed
    MessageBox MB_ICONSTOP "Сначала закрой OBS, затем запусти установщик снова. Эфир не будет остановлен автоматически."
    Abort
closed:
FunctionEnd

Function .onVerifyInstDir
    ${GetFileName} "$INSTDIR" $0
    StrCmp $0 "stream-guard" valid
    Abort
valid:
FunctionEnd

Section "Фильтр OBS и локальные модели RU/EN (обязательно)" Main
    SectionIn RO
    ; Remove only the previous installer's exact runtime names after verifying
    ; ownership. Unrelated files in that folder are preserved.
    IfFileExists "$INSTDIR\stream-guard.install-marker" 0 copy_files
    FileOpen $0 "$INSTDIR\stream-guard.install-marker" r
    FileRead $0 $1
    FileClose $0
    StrCmp $1 "StreamGuardOBS-0.2-installed" 0 copy_files
    Delete "$INSTDIR\bin\64bit\stream-guard.dll"
    Delete "$INSTDIR\bin\64bit\libvosk.dll"
    Delete "$INSTDIR\bin\64bit\libgcc_s_seh-1.dll"
    Delete "$INSTDIR\bin\64bit\libstdc++-6.dll"
    Delete "$INSTDIR\bin\64bit\libwinpthread-1.dll"
    RMDir "$INSTDIR\bin\64bit"
    RMDir "$INSTDIR\bin"
copy_files:
    SetOutPath "$INSTDIR"
    File /r "${SG_STAGE}\*"
    FileOpen $0 "$INSTDIR\stream-guard.install-marker" w
    FileWrite $0 "StreamGuardOBS-0.3-installed"
    FileClose $0
    WriteUninstaller "$INSTDIR\Uninstall.exe"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\StreamGuardOBS" "DisplayName" "Stream Guard for OBS"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\StreamGuardOBS" "DisplayVersion" "${SG_VERSION}"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\StreamGuardOBS" "Publisher" "Stream Guard contributors"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\StreamGuardOBS" "InstallLocation" "$INSTDIR"
    WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\StreamGuardOBS" "UninstallString" '$\"$INSTDIR\Uninstall.exe$\"'
    WriteRegDWORD HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\StreamGuardOBS" "NoModify" 1
    WriteRegDWORD HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\StreamGuardOBS" "NoRepair" 1
SectionEnd

Section /o "Однократно добавить фильтр к настроенным Mic/Aux и Desktop Audio" Auto
    FileOpen $0 "$INSTDIR\data\auto-attach.flag" w
    FileWrite $0 "Enabled by installer component selection."
    FileClose $0
SectionEnd

Section -Finalize
    ${IfNot} ${SectionIsSelected} ${Auto}
        Delete "$INSTDIR\data\auto-attach.flag"
    ${EndIf}
SectionEnd

Function un.onInit
    SetShellVarContext all
    SetRegView 64
    nsExec::ExecToStack '"$SYSDIR\tasklist.exe" /FI "IMAGENAME eq obs64.exe" /NH'
    Pop $0
    Pop $1
    ${UnStrStr} $2 $1 "obs64.exe"
    StrCmp $2 "" closed
    MessageBox MB_ICONSTOP "Сначала закрой OBS. Удаление отменено."
    Abort
closed:
    ; Only remove the installer-owned plugin directory, never an arbitrary path.
    GetFullPathName $INSTDIR "$INSTDIR"
    ${GetFileName} "$INSTDIR" $0
    StrCmp $0 "stream-guard" 0 unsafe
    IfFileExists "$INSTDIR\stream-guard.install-marker" 0 unsafe
    FileOpen $0 "$INSTDIR\stream-guard.install-marker" r
    FileRead $0 $1
    FileClose $0
    StrCmp $1 "StreamGuardOBS-0.3-installed" safe unsafe
unsafe:
    MessageBox MB_ICONSTOP "Папка не подтверждена как установка Stream Guard. Автоматическое удаление отменено."
    Abort
safe:
FunctionEnd

Section "Uninstall"
    ; The normalized absolute parent and ownership marker are verified above.
    Delete "$INSTDIR\stream-guard.dll"
    Delete "$INSTDIR\libvosk.dll"
    Delete "$INSTDIR\libgcc_s_seh-1.dll"
    Delete "$INSTDIR\libstdc++-6.dll"
    Delete "$INSTDIR\libwinpthread-1.dll"
    RMDir /r "$INSTDIR\data"
    Delete "$INSTDIR\stream-guard.install-marker"
    Delete "$INSTDIR\Uninstall.exe"
    RMDir "$INSTDIR"
    DeleteRegKey HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\StreamGuardOBS"
SectionEnd
