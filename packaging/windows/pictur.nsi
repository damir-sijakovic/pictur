; SPDX-FileCopyrightText: 2026 Damir Sijakovic
; SPDX-License-Identifier: GPL-3.0-only
;
; The Windows installer: Pictur-Setup-x64.exe from the folder package-windows.sh packs (pictur.exe, its DLLs,
; resources/). Built on Linux with NSIS:
;   makensis -DDIST=<folder> -DVERSION=<x.y.z> -DOUTFILE=<setup.exe> [-DICON=<pictur.ico>] pictur.nsi
;
; Installs for all users into Program Files\Pictur, with a Start menu shortcut, an uninstaller in Settings > Apps,
; and (each optional) a desktop shortcut, .pictur files opening in Pictur, and Pictur in the images' "Open with".
; The user's settings (%APPDATA%\Pictur) are left alone, by updates and by the uninstaller.

Unicode true
!include "MUI2.nsh"
!include "x64.nsh"

!ifndef DIST | VERSION | OUTFILE
    !error "Give -DDIST, -DVERSION and -DOUTFILE (package-windows.sh does)."
!endif

!define APP "Pictur"
!define PUBLISHER "Damir Sijakovic"
!define UNINSTALL_KEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\Pictur"
!define PROGID "Pictur.Image"

Name "${APP}"
OutFile "${OUTFILE}"
InstallDir "$PROGRAMFILES64\${APP}"
InstallDirRegKey HKLM "${UNINSTALL_KEY}" "InstallLocation"
RequestExecutionLevel admin
SetCompressor /SOLID lzma
BrandingText "${APP} ${VERSION}"

VIProductVersion "${VERSION}.0"
VIAddVersionKey "ProductName" "${APP}"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "FileDescription" "${APP} installer"
VIAddVersionKey "CompanyName" "${PUBLISHER}"
VIAddVersionKey "LegalCopyright" "${PUBLISHER}"

!ifdef ICON
    !define MUI_ICON "${ICON}"
    !define MUI_UNICON "${ICON}"
!endif
!define MUI_ABORTWARNING
!define MUI_COMPONENTSPAGE_SMALLDESC
!define MUI_FINISHPAGE_RUN "$INSTDIR\pictur.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Start ${APP}"

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

Function .onInit
    ${IfNot} ${RunningX64}
        MessageBox MB_ICONSTOP "${APP} needs 64-bit Windows."
        Abort
    ${EndIf}
    SetRegView 64
    SetShellVarContext all ; shortcuts for every user, as the program is
FunctionEnd

Function un.onInit
    SetRegView 64
    SetShellVarContext all
FunctionEnd

Section "${APP}" SecMain
    SectionIn RO
    ; An update: what the last version installed goes first, so no old DLLs or resources are left mixed in.
    ${If} ${FileExists} "$INSTDIR\pictur.exe"
        RMDir /r "$INSTDIR\resources"
        RMDir /r "$INSTDIR\licenses"
        Delete "$INSTDIR\*.dll"
    ${EndIf}
    SetOutPath "$INSTDIR"
    File /r "${DIST}/*"
    WriteUninstaller "$INSTDIR\Uninstall.exe"

    CreateShortCut "$SMPROGRAMS\${APP}.lnk" "$INSTDIR\pictur.exe"

    ; Settings > Apps.
    WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayName" "${APP}"
    WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayVersion" "${VERSION}"
    WriteRegStr HKLM "${UNINSTALL_KEY}" "Publisher" "${PUBLISHER}"
    WriteRegStr HKLM "${UNINSTALL_KEY}" "DisplayIcon" "$INSTDIR\pictur.exe"
    WriteRegStr HKLM "${UNINSTALL_KEY}" "InstallLocation" "$INSTDIR"
    WriteRegStr HKLM "${UNINSTALL_KEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
    WriteRegStr HKLM "${UNINSTALL_KEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
    WriteRegDWORD HKLM "${UNINSTALL_KEY}" "NoModify" 1
    WriteRegDWORD HKLM "${UNINSTALL_KEY}" "NoRepair" 1
    SectionGetSize ${SecMain} $0
    WriteRegDWORD HKLM "${UNINSTALL_KEY}" "EstimatedSize" $0
SectionEnd

Section "Desktop shortcut" SecDesktop
    CreateShortCut "$DESKTOP\${APP}.lnk" "$INSTDIR\pictur.exe"
SectionEnd

Section "Open .pictur files with ${APP}" SecPictur
    WriteRegStr HKLM "Software\Classes\${PROGID}" "" "Pictur Image"
    WriteRegStr HKLM "Software\Classes\${PROGID}\DefaultIcon" "" "$INSTDIR\pictur.exe,0"
    WriteRegStr HKLM "Software\Classes\${PROGID}\shell\open\command" "" '"$INSTDIR\pictur.exe" "%1"'
    WriteRegStr HKLM "Software\Classes\.pictur" "" "${PROGID}"
    WriteRegStr HKLM "Software\Classes\.pictur\OpenWithProgids" "${PROGID}" ""
    System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'
SectionEnd

; Offered in each image type's "Open with" list; the type's default program stays as it was.
!macro OpenWith EXT
    WriteRegStr HKLM "Software\Classes\.${EXT}\OpenWithProgids" "${PROGID}" ""
    WriteRegStr HKLM "Software\Classes\Applications\pictur.exe\SupportedTypes" ".${EXT}" ""
!macroend
!macro UnOpenWith EXT
    DeleteRegValue HKLM "Software\Classes\.${EXT}\OpenWithProgids" "${PROGID}"
!macroend

Section "Add ${APP} to images' $\"Open with$\"" SecOpenWith
    WriteRegStr HKLM "Software\Classes\${PROGID}" "" "Pictur Image"
    WriteRegStr HKLM "Software\Classes\${PROGID}\shell\open\command" "" '"$INSTDIR\pictur.exe" "%1"'
    WriteRegStr HKLM "Software\Classes\Applications\pictur.exe" "FriendlyAppName" "${APP}"
    WriteRegStr HKLM "Software\Classes\Applications\pictur.exe\shell\open\command" "" '"$INSTDIR\pictur.exe" "%1"'
    !insertmacro OpenWith "png"
    !insertmacro OpenWith "jpg"
    !insertmacro OpenWith "jpeg"
    !insertmacro OpenWith "bmp"
    !insertmacro OpenWith "gif"
    !insertmacro OpenWith "webp"
    !insertmacro OpenWith "jxl"
    !insertmacro OpenWith "tga"
    System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
    !insertmacro MUI_DESCRIPTION_TEXT ${SecMain} "The program, its libraries and resources, and a Start menu shortcut."
    !insertmacro MUI_DESCRIPTION_TEXT ${SecDesktop} "A shortcut to ${APP} on the desktop."
    !insertmacro MUI_DESCRIPTION_TEXT ${SecPictur} "Double-clicking a .pictur file opens it in ${APP}."
    !insertmacro MUI_DESCRIPTION_TEXT ${SecOpenWith} "${APP} is offered when you right-click a PNG, JPEG, BMP, GIF, WebP, JPEG XL or TGA file and choose Open with. Their usual program stays the same."
!insertmacro MUI_FUNCTION_DESCRIPTION_END

Section "Uninstall"
    Delete "$SMPROGRAMS\${APP}.lnk"
    Delete "$DESKTOP\${APP}.lnk"
    ; Only a folder that holds Pictur is emptied (never a folder the user pointed the installer at by mistake).
    ${If} ${FileExists} "$INSTDIR\pictur.exe"
        RMDir /r "$INSTDIR\resources"
        Delete "$INSTDIR\*.dll"
        RMDir /r "$INSTDIR\licenses"
        Delete "$INSTDIR\LICENSE.txt"
        Delete "$INSTDIR\THIRD_PARTY.md"
        Delete "$INSTDIR\pictur.exe"
        Delete "$INSTDIR\Uninstall.exe"
        RMDir "$INSTDIR"
    ${EndIf}

    ; .pictur files and Open with, if they were chosen.
    ReadRegStr $0 HKLM "Software\Classes\.pictur" ""
    ${If} $0 == "${PROGID}"
        DeleteRegKey HKLM "Software\Classes\.pictur"
    ${EndIf}
    !insertmacro UnOpenWith "png"
    !insertmacro UnOpenWith "jpg"
    !insertmacro UnOpenWith "jpeg"
    !insertmacro UnOpenWith "bmp"
    !insertmacro UnOpenWith "gif"
    !insertmacro UnOpenWith "webp"
    !insertmacro UnOpenWith "jxl"
    !insertmacro UnOpenWith "tga"
    DeleteRegKey HKLM "Software\Classes\Applications\pictur.exe"
    DeleteRegKey HKLM "Software\Classes\${PROGID}"
    DeleteRegKey HKLM "${UNINSTALL_KEY}"
    System::Call 'shell32::SHChangeNotify(i 0x08000000, i 0, p 0, p 0)'
SectionEnd
