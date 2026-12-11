# Limits: system calls through the PowerPC ABI

Bound = the row's ABI calls x the call floor, 1.40 ns (the fastest call through sys_abi_bench's loop, the empty function or a row, over 3 runs). Ceiling = original / bound.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| CurlOpenTitleBackingFile | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| EnumerateMediaObjects | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| EnumerateMediaObjects_ | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| EnumerateMediaObjects_0 | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| EnumerateMediaObjects_1 | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| ExReadModifyWriteXConfigSettingUlong (retail flags) | through the ABI | 3.3 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| ExSetXConfigSetting (video flags) | through the ABI | 3.3 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| GetCurrentThreadId | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| GetLastError | through the ABI | 3.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| GetModuleHandleA | through the ABI | 19.0 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| GetSystemTimeAsFileTime | through the ABI | 20.4 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| GetTickCount | through the ABI | 17.7 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| HalGetCurrentAVPack | through the ABI | 2.7 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| HalOpenCloseODDTray (close) | through the ABI | 3.5 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| HalSendSMCMessage (temperatures) | through the ABI | 5.8 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| KeQueryInterruptTime | through the ABI | 16.7 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| KeSetPriorityThread | through the ABI | 10.8 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| LDICreateDecompression + Destroy | through the ABI | 33.8 | 2.80 | 2 ABI calls x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| LDIDecompress (stream: 32 chunks, 1 MiB) | through the ABI | 2717820.0 | 47.60 | 34 ABI calls x 1.40 ns floor; ceiling 48x; the call's own work above the floor |
| LDIResetDecompression | through the ABI | 10.6 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| lstrlenW | through the ABI | 7.3 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| MicDeviceRequest (status) | through the ABI | 3.2 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| NetDll_WSAStartupEx | through the ABI | 7.7 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 52x; the call's own work above the floor |
| NetDll_XHttpOpen | through the ABI | 3.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| NetDll_XHttpStartup | through the ABI | 3.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| NetDll_XNetStartupEx | through the ABI | 6.2 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 52x; the call's own work above the floor |
| NtCancelIoFile (not a file) | through the ABI | 13.8 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| NtCancelTimer (idle timer; original: no handle) | through the ABI | 20.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 4x; the call's own work above the floor |
| ObCreateObject (named, 0x40 B) | through the ABI | 18.8 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| ObCreateObject (unnamed, 0x40 B) | through the ABI | 10.2 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 52x; the call's own work above the floor |
| ObLookupAnyThreadByThreadId (unknown id) | through the ABI | 10.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| QueryPerformanceFrequency | through the ABI | 2.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| RmcDeviceRequest (status) | through the ABI | 2.5 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| RtlCompareMemoryUlong (256 bytes equal) | through the ABI | 6.6 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 4x; the call's own work above the floor |
| RtlDowncaseUnicodeChar | through the ABI | 2.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| RtlGetLastError | through the ABI | 3.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| RtlGetStackLimits | through the ABI | 2.7 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| RtlImageDirectoryEntryToData (file) | through the ABI | 7.5 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| RtlRandom | through the ABI | 6.2 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| RtlRip | through the ABI | 3.7 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| RtlSetLastNTError | through the ABI | 6.0 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamAllocEx (physical 9 KB, + XamFree) | through the ABI | 152.2 | 2.80 | 2 ABI calls x 1.40 ns floor; ceiling 25x; the call's own work above the floor |
| XamAllocEx (virtual 9 KB, + XamFree) | through the ABI | 108.6 | 2.80 | 2 ABI calls x 1.40 ns floor; ceiling 25x; the call's own work above the floor |
| XamAvatarBeginEnumAssets | through the ABI | 4.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamAvatarEndEnumAssets | through the ABI | 4.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamAvatarEnumAssets | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamAvatarGenerateMipMaps | through the ABI | 4.0 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamAvatarGetAssetBinary | through the ABI | 4.0 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 52x; the call's own work above the floor |
| XamAvatarGetAssetIcon | through the ABI | 4.2 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamAvatarGetAssets | through the ABI | 4.0 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamAvatarGetAssetsResultSize | through the ABI | 4.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamAvatarGetInstalledAssetPackageDescription | through the ABI | 13.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 53x; the call's own work above the floor |
| XamAvatarGetInstrumentation | through the ABI | 3.7 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamAvatarGetManifestLocalUser | through the ABI | 15.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamAvatarGetManifestsByXuid | through the ABI | 3.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamAvatarGetMetadataRandom | through the ABI | 3.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamAvatarGetMetadataSignedOutProfile | through the ABI | 3.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamAvatarGetMetadataSignedOutProfileCount | through the ABI | 4.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamAvatarLoadAnimation | through the ABI | 4.2 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamAvatarManifestGetBodyType | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamAvatarReinstallAwardedAsset | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamAvatarSetCustomAsset | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamAvatarSetManifest (in memory) | through the ABI | 16.3 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 56x; the call's own work above the floor |
| XamAvatarSetMocks | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamAvatarWearNow | through the ABI | 4.3 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamContentCreateEnumeratorInternal (2, + NtClose) | through the ABI | 110329.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 52x; the call's own work above the floor |
| XamContentGetAttributesInternal | through the ABI | 20331.4 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamContentGetDeviceVolumePath | through the ABI | 6.0 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamContentGetLocalizedDeviceData (disc) | through the ABI | 13.4 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamContentGetLocalizedDeviceData (drive) | through the ABI | 16312.5 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamContentGetLocalizedString | through the ABI | 11.2 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamContentGetMetaDataInternal | through the ABI | 57620.4 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamContentLaunchImageFromFileInternal | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamContentLaunchImageInternal | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamContentLaunchImageInternalEx | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamContentRegisterChangeCallback | through the ABI | 3.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 52x; the call's own work above the floor |
| XamContentResolveInternal (mounted again) | through the ABI | 49.2 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamContentSetThumbnailInternal (4 B) | through the ABI | 188665.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamDoesOmniNeedConfiguration | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamFirstRunExperienceShouldRun | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 52x; the call's own work above the floor |
| XamGetActiveDashAppInfo | through the ABI | 3.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamGetCachedTitleName | through the ABI | 20.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamGetCountry | through the ABI | 2.7 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamGetDashBackstackData | through the ABI | 3.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamGetDashContext | through the ABI | 2.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamGetDvrStorage | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamGetLanguage | through the ABI | 4.8 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamGetLanguageLocaleFallbackString | through the ABI | 5.0 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamGetLanguageTypeface | through the ABI | 16.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamGetLanguageTypefacePatch | through the ABI | 4.3 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamGetLiveHiveValueA | through the ABI | 4.4 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamGetLiveHiveValueW | through the ABI | 4.3 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamGetLocaleDateFormat | through the ABI | 2.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamGetOnlineCountryFeatures | through the ABI | 6.2 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamGetOnlineLanguageAndCountry | through the ABI | 4.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamGetStagingMode | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamInputNonControllerGetRaw | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamInputNonControllerGetRawEx | through the ABI | 2.3 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamInputNonControllerSetRaw | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamInputNonControllerSetRawEx | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamIptvGetServiceName | through the ABI | 4.7 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamIsChildAccountSignedIn | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamIsCurrentTitleDash | through the ABI | 3.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 53x; the call's own work above the floor |
| XamIsIptvEnabled | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamIsNatalPlaybackEnabled | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamIsNuiAutomationEnabled | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamIsNuiUIActive | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamIsSystemExperienceTitleId | through the ABI | 2.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamIsSystemTitleId | through the ABI | 3.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamIsXbox1TitleId | through the ABI | 2.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 48x; the call's own work above the floor |
| XamLoaderGetMediaInfo | through the ABI | 3.3 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamLoaderGetMediaInfoEx | through the ABI | 3.5 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamLoaderRegisterLaunchRequestCallback | through the ABI | 3.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 53x; the call's own work above the floor |
| XamLogLocalizationEtx | through the ABI | 2.3 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamLookupCommonStringByIndex | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamMediaVerificationClose | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamMediaVerificationCreate | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamMediaVerificationFailedBlocks | through the ABI | 4.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamMediaVerificationInject | through the ABI | 1.4 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; at the call floor |
| XamMediaVerificationVerify (no callback) | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamNetworkStorageHasUserEnabledStorage (preference on) | through the ABI | 3.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 52x; the call's own work above the floor |
| XamNetworkStorageUserHasPrivilege | through the ABI | 2.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamNuiCameraElevationGetAngle | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamNuiCameraGetTiltControllerType | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamNuiCameraSetFlags | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamNuiCameraTiltGetStatus | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamNuiCameraTiltSetCallback | through the ABI | 3.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamNuiGetDepthCalibration | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamNuiHudGetEngagedTrackingID | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamNuiHudGetInitializeFlags | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamNuiHudGetVersions | through the ABI | 3.5 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamNuiHudIsEnabled | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamNuiHudSetEngagedTrackingID | through the ABI | 2.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamNuiIdentityAbort | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamNuiIdentityEnrollForSignIn | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamNuiIdentityGetSessionId | through the ABI | 3.3 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamNuiIsChatMicEnabled | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamNuiIsDeviceReady | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamNuiPlayerEngagementUpdate | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamNuiSkeletonGetBestSkeletonIndex | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamProfileClose (not mounted) | through the ABI | 12.0 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamProfileCreate | through the ABI | 4.2 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamProfileCreateEnumerator (+ NtClose) | through the ABI | 56.5 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamProfileEnumerate (at the end) | through the ABI | 14.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamProfileFindAccount | through the ABI | 11.7 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamProfileGetCreationStatus | through the ABI | 3.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamProfileGetLiveLegalLocale | through the ABI | 22.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamProfileLoadAccountInfo | through the ABI | 11.5 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamProfileOpen (mounted again) | through the ABI | 60.4 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamProfileOpen + XamProfileClose (mounted, unmounted) | through the ABI | 434.0 | 2.80 | 2 ABI calls x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XampWebInstrumentationSetProfileCounts | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XampXAuthGetTitleBuffer | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XampXAuthShutdown | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XampXAuthStartup | through the ABI | 3.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamQueryLiveHiveA | through the ABI | 4.6 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamReadString | through the ABI | 4.4 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamReadTile | through the ABI | 4.6 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamReadTileEx | through the ABI | 4.8 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamSetActiveDashAppInfo | through the ABI | 3.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamSetCountry (the same) | through the ABI | 2.7 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamSetDashContext | through the ABI | 4.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamSetDvrStorage | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamShowCreateProfileUI (no listener) | through the ABI | 5.2 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamShowCreateProfileUIEx (no listener) | through the ABI | 5.0 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamShowEditProfileUI (no listener) | through the ABI | 5.2 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 52x; the call's own work above the floor |
| XamShowForcedNameChangeUI (no listener) | through the ABI | 4.5 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamShowGamerCardUI (no listener) | through the ABI | 5.0 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamShowGoldUpgradeUI | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamShowMarketplaceUIEx | through the ABI | 5.2 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamShowMultiplayerUpgradeUI | through the ABI | 2.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamShowNuiDeviceSelectorUI | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamShowNuiDirtyDiscErrorUI | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamShowNuiGuideUI | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 48x; the call's own work above the floor |
| XamShowNuiHardwareRequiredUI | through the ABI | 3.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamShowNuiMessageBoxUI | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamShowNuiSigninUI | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamShowSigninUIEx | through the ABI | 5.8 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamUpdateGetBaseSystemVersion | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamUpdateGetCurrentSystemVersion | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamUserCreateTitlesPlayedEnumerator (+ NtClose) | through the ABI | 57.0 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamUserGetCachedUserFlags | through the ABI | 6.8 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamUserGetIndexFromXUID | through the ABI | 3.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamUserGetOnlineLanguageFromXUID | through the ABI | 3.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamUserGetSubscriptionType | through the ABI | 4.5 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamUserGetUserFlags | through the ABI | 6.6 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamUserGetUserFlagsFromXUID | through the ABI | 5.6 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamUserGetUserTenure | through the ABI | 3.7 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamUserIsGuest | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamUserIsParentalControlled | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamUserIsUnsafeProgrammingAllowed | through the ABI | 3.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamUserLogon | through the ABI | 4.0 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamUserLogonEx | through the ABI | 4.0 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamUserNuiEnableBiometric | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamUserNuiGetUserIndex | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamUserNuiGetUserIndexForBind | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XamUserNuiGetUserIndexForSignin | through the ABI | 3.3 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamUserReadUserPreference | through the ABI | 4.7 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamUserWriteUserPreference | through the ABI | 5.2 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XamVoiceGetMicArrayStatus | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XamXStudioRequest | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XapiFormatTimeOut | through the ABI | 2.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XapipGetLocale | through the ABI | 16.3 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XAutomationpUnbindController | through the ABI | 2.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XeCryptBnDwLePkcs1Format (256 B) | through the ABI | 8.3 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XeCryptBnQw_Copy (16 words) | through the ABI | 3.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XeCryptBnQwBeSigFormat | through the ABI | 899.5 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XeCryptBnQwNeModInv | through the ABI | 3.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XeCryptBnQwNeModMul (16 words) | through the ABI | 403.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XeCryptDesCbc | through the ABI | 2157.2 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XeCryptDesEcb | through the ABI | 67.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XeCryptDesKey | through the ABI | 47.8 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XeCryptHmacMd5 | through the ABI | 539.6 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XeCryptHmacShaFinal | through the ABI | 88.2 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XeCryptHmacShaInit | through the ABI | 12.3 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XeCryptHmacShaUpdate | through the ABI | 115.0 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XeCryptHmacShaVerify | through the ABI | 187.5 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XeCryptMd5 | through the ABI | 440.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XeCryptMd5Final | through the ABI | 101.2 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XeCryptMd5Init | through the ABI | 2.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XeCryptMd5Update | through the ABI | 353.3 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XeCryptSha256 | through the ABI | 155.4 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XeCryptSha512Final | through the ABI | 178.7 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XeCryptSha512Init | through the ABI | 4.2 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XeCryptSha512Update (256 B) | through the ABI | 288.7 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XeKeysGetConsoleID | through the ABI | 3.3 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XeKeysGetConsoleType | through the ABI | 2.7 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| XeKeysGetKeyProperties | through the ABI | 2.7 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 50x; the call's own work above the floor |
| XexLoadExecutable (not loaded) | through the ABI | 25.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XexLoadImageFromMemory (not loaded) | through the ABI | 25.4 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XGetAudioFlags | through the ABI | 2.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XGetOverlappedExtendedError | through the ABI | 3.1 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XNotifyBroadcast (no listener) | through the ABI | 4.2 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XNotifyQueueUI | through the ABI | 1.9 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 49x; the call's own work above the floor |
| XTLGetLanguageV2 | through the ABI | 4.6 | 1.40 | 1 ABI call x 1.40 ns floor; ceiling 51x; the call's own work above the floor |
| KeDelayExecutionThread (0) | through the ABI | 190.2 | 181.80 | 1 ABI call x 1.40 ns floor + the host thread's yield (std::this_thread::yield alone, 180.4 ns, the OS's); no original |
| KeDelayExecutionThread (0, alertable) | through the ABI | 187.7 | 181.80 | 1 ABI call x 1.40 ns floor + the host thread's yield (std::this_thread::yield alone, 180.4 ns, the OS's); no original |
