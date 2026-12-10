# Limits: system calls through the PowerPC ABI

Bound = the row's ABI calls x the call floor, 2.05 ns (an empty function through sys_abi_bench's loop, fastest of 3 runs). Ceiling = original / bound.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| EnumerateMediaObjects | through the ABI | 1.9 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; at the call floor |
| EnumerateMediaObjects_ | through the ABI | 2.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 71x; at the call floor |
| EnumerateMediaObjects_0 | through the ABI | 2.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; at the call floor |
| EnumerateMediaObjects_1 | through the ABI | 2.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 56x; at the call floor |
| ExReadModifyWriteXConfigSettingUlong (retail flags) | through the ABI | 3.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 35x; the call's own work above the floor |
| ExSetXConfigSetting (video flags) | through the ABI | 3.7 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| GetCurrentThreadId | through the ABI | 3.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 52x; the call's own work above the floor |
| GetLastError | through the ABI | 3.7 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 50x; the call's own work above the floor |
| GetModuleHandleA | through the ABI | 28.4 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; the call's own work above the floor |
| GetSystemTimeAsFileTime | through the ABI | 23.4 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 55x; the call's own work above the floor |
| GetTickCount | through the ABI | 19.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 72x; the call's own work above the floor |
| HalGetCurrentAVPack | through the ABI | 3.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 72x; the call's own work above the floor |
| HalOpenCloseODDTray (close) | through the ABI | 3.7 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 33x; the call's own work above the floor |
| HalSendSMCMessage (temperatures) | through the ABI | 7.6 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| KeQueryInterruptTime | through the ABI | 17.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 54x; the call's own work above the floor |
| KeSetPriorityThread | through the ABI | 17.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; the call's own work above the floor |
| LDICreateDecompression + Destroy | through the ABI | 33.5 | 4.10 | 2 ABI calls x 2.05 ns floor; ceiling 36x; the call's own work above the floor |
| LDIDecompress (stream: 32 chunks, 1 MiB) | through the ABI | 3048195.0 | 69.70 | 34 ABI calls x 2.05 ns floor; ceiling 36x; the call's own work above the floor |
| LDIResetDecompression | through the ABI | 18.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 54x; the call's own work above the floor |
| lstrlenW | through the ABI | 11.9 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 72x; the call's own work above the floor |
| MicDeviceRequest (status) | through the ABI | 3.6 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| NetDll_WSAStartupEx | through the ABI | 7.9 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 45x; the call's own work above the floor |
| NetDll_XHttpOpen | through the ABI | 3.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 54x; the call's own work above the floor |
| NetDll_XHttpStartup | through the ABI | 3.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| NetDll_XNetStartupEx | through the ABI | 6.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| NtCancelIoFile (not a file) | through the ABI | 13.6 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| ObCreateObject (named, 0x40 B) | through the ABI | 18.7 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 44x; the call's own work above the floor |
| ObCreateObject (unnamed, 0x40 B) | through the ABI | 16.4 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 51x; the call's own work above the floor |
| ObLookupAnyThreadByThreadId (unknown id) | through the ABI | 10.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 33x; the call's own work above the floor |
| QueryPerformanceFrequency | through the ABI | 4.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 54x; the call's own work above the floor |
| RtlDowncaseUnicodeChar | through the ABI | 3.4 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 51x; the call's own work above the floor |
| RtlGetLastError | through the ABI | 3.9 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 52x; the call's own work above the floor |
| RtlGetStackLimits | through the ABI | 4.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 48x; the call's own work above the floor |
| RtlImageDirectoryEntryToData (file) | through the ABI | 11.6 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; the call's own work above the floor |
| RtlRandom | through the ABI | 8.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 51x; the call's own work above the floor |
| RtlRip | through the ABI | 4.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 67x; the call's own work above the floor |
| RtlSetLastNTError | through the ABI | 9.4 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 68x; the call's own work above the floor |
| XamAllocEx (physical 9 KB, + XamFree) | through the ABI | 149.0 | 4.10 | 2 ABI calls x 2.05 ns floor; ceiling 17x; the call's own work above the floor |
| XamAllocEx (virtual 9 KB, + XamFree) | through the ABI | 107.9 | 4.10 | 2 ABI calls x 2.05 ns floor; ceiling 22x; the call's own work above the floor |
| XamAvatarBeginEnumAssets | through the ABI | 5.7 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 52x; the call's own work above the floor |
| XamAvatarEndEnumAssets | through the ABI | 5.6 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 55x; the call's own work above the floor |
| XamAvatarEnumAssets | through the ABI | 2.4 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 55x; at the call floor |
| XamAvatarGenerateMipMaps | through the ABI | 6.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 72x; the call's own work above the floor |
| XamAvatarGetAssetBinary | through the ABI | 4.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| XamAvatarGetAssetIcon | through the ABI | 4.9 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 33x; the call's own work above the floor |
| XamAvatarGetAssets | through the ABI | 5.9 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 72x; the call's own work above the floor |
| XamAvatarGetAssetsResultSize | through the ABI | 4.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; the call's own work above the floor |
| XamAvatarGetInstalledAssetPackageDescription | through the ABI | 24.7 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 50x; the call's own work above the floor |
| XamAvatarGetInstrumentation | through the ABI | 5.5 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 71x; the call's own work above the floor |
| XamAvatarGetManifestLocalUser | through the ABI | 24.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 54x; the call's own work above the floor |
| XamAvatarGetManifestsByXuid | through the ABI | 5.5 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 51x; the call's own work above the floor |
| XamAvatarGetMetadataRandom | through the ABI | 6.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; the call's own work above the floor |
| XamAvatarGetMetadataSignedOutProfile | through the ABI | 4.7 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; the call's own work above the floor |
| XamAvatarGetMetadataSignedOutProfileCount | through the ABI | 6.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; the call's own work above the floor |
| XamAvatarLoadAnimation | through the ABI | 4.6 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 45x; the call's own work above the floor |
| XamAvatarManifestGetBodyType | through the ABI | 2.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 55x; at the call floor |
| XamAvatarReinstallAwardedAsset | through the ABI | 2.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 56x; at the call floor |
| XamAvatarSetCustomAsset | through the ABI | 2.4 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 49x; at the call floor |
| XamAvatarSetManifest (in memory) | through the ABI | 27.6 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 55x; the call's own work above the floor |
| XamAvatarSetMocks | through the ABI | 2.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 56x; at the call floor |
| XamAvatarWearNow | through the ABI | 5.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; the call's own work above the floor |
| XamContentCreateEnumeratorInternal (2, + NtClose) | through the ABI | 121678.5 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 35x; the call's own work above the floor |
| XamContentGetAttributesInternal | through the ABI | 24188.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; the call's own work above the floor |
| XamContentGetDeviceVolumePath | through the ABI | 9.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; the call's own work above the floor |
| XamContentGetLocalizedDeviceData (disc) | through the ABI | 13.4 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| XamContentGetLocalizedDeviceData (drive) | through the ABI | 19299.5 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 51x; the call's own work above the floor |
| XamContentGetLocalizedString | through the ABI | 11.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| XamContentGetMetaDataInternal | through the ABI | 68135.5 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| XamContentLaunchImageFromFileInternal | through the ABI | 2.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; at the call floor |
| XamContentLaunchImageInternal | through the ABI | 2.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 70x; at the call floor |
| XamContentLaunchImageInternalEx | through the ABI | 1.9 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; at the call floor |
| XamContentRegisterChangeCallback | through the ABI | 2.9 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; at the call floor |
| XamContentResolveInternal (mounted again) | through the ABI | 49.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| XamContentSetThumbnailInternal (4 B) | through the ABI | 217904.5 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| XamDoesOmniNeedConfiguration | through the ABI | 1.9 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; at the call floor |
| XamFirstRunExperienceShouldRun | through the ABI | 2.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; at the call floor |
| XamGetActiveDashAppInfo | through the ABI | 5.7 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 51x; the call's own work above the floor |
| XamGetCachedTitleName | through the ABI | 39.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 50x; the call's own work above the floor |
| XamGetCountry | through the ABI | 2.7 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 33x; at the call floor |
| XamGetDashBackstackData | through the ABI | 4.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; the call's own work above the floor |
| XamGetDashContext | through the ABI | 3.9 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 74x; the call's own work above the floor |
| XamGetDvrStorage | through the ABI | 2.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 33x; at the call floor |
| XamGetLanguage | through the ABI | 4.9 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; the call's own work above the floor |
| XamGetLanguageLocaleFallbackString | through the ABI | 7.4 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; the call's own work above the floor |
| XamGetLanguageTypeface | through the ABI | 29.9 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 54x; the call's own work above the floor |
| XamGetLanguageTypefacePatch | through the ABI | 4.5 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| XamGetLiveHiveValueA | through the ABI | 4.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| XamGetLiveHiveValueW | through the ABI | 4.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 33x; the call's own work above the floor |
| XamGetLocaleDateFormat | through the ABI | 3.5 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 52x; the call's own work above the floor |
| XamGetOnlineCountryFeatures | through the ABI | 10.7 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 55x; the call's own work above the floor |
| XamGetOnlineLanguageAndCountry | through the ABI | 5.4 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 49x; the call's own work above the floor |
| XamGetStagingMode | through the ABI | 2.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 33x; at the call floor |
| XamInputNonControllerGetRaw | through the ABI | 2.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 36x; at the call floor |
| XamInputNonControllerGetRawEx | through the ABI | 3.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 49x; the call's own work above the floor |
| XamInputNonControllerSetRaw | through the ABI | 2.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; at the call floor |
| XamInputNonControllerSetRawEx | through the ABI | 2.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 71x; at the call floor |
| XamIptvGetServiceName | through the ABI | 6.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 50x; the call's own work above the floor |
| XamIsChildAccountSignedIn | through the ABI | 2.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 69x; at the call floor |
| XamIsCurrentTitleDash | through the ABI | 4.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 56x; the call's own work above the floor |
| XamIsIptvEnabled | through the ABI | 2.4 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 54x; at the call floor |
| XamIsNatalPlaybackEnabled | through the ABI | 1.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 66x; at the call floor |
| XamIsNuiAutomationEnabled | through the ABI | 2.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 33x; at the call floor |
| XamIsNuiUIActive | through the ABI | 2.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; at the call floor |
| XamIsSystemExperienceTitleId | through the ABI | 3.5 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 52x; the call's own work above the floor |
| XamIsSystemTitleId | through the ABI | 3.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 74x; the call's own work above the floor |
| XamIsXbox1TitleId | through the ABI | 3.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 68x; the call's own work above the floor |
| XamLoaderGetMediaInfo | through the ABI | 3.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| XamLoaderGetMediaInfoEx | through the ABI | 3.7 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| XamLoaderRegisterLaunchRequestCallback | through the ABI | 2.9 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 35x; at the call floor |
| XamLogLocalizationEtx | through the ABI | 2.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 33x; at the call floor |
| XamLookupCommonStringByIndex | through the ABI | 2.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 35x; at the call floor |
| XamMediaVerificationClose | through the ABI | 2.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 55x; at the call floor |
| XamMediaVerificationCreate | through the ABI | 2.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 55x; at the call floor |
| XamMediaVerificationFailedBlocks | through the ABI | 5.7 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 75x; the call's own work above the floor |
| XamMediaVerificationInject | through the ABI | 2.4 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; at the call floor |
| XamMediaVerificationVerify (no callback) | through the ABI | 2.9 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 54x; at the call floor |
| XamNetworkStorageHasUserEnabledStorage (preference on) | through the ABI | 5.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 69x; the call's own work above the floor |
| XamNetworkStorageUserHasPrivilege | through the ABI | 3.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| XamNuiCameraElevationGetAngle | through the ABI | 2.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 33x; at the call floor |
| XamNuiCameraGetTiltControllerType | through the ABI | 2.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; at the call floor |
| XamNuiCameraSetFlags | through the ABI | 2.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; at the call floor |
| XamNuiCameraTiltGetStatus | through the ABI | 2.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; at the call floor |
| XamNuiCameraTiltSetCallback | through the ABI | 3.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| XamNuiGetDepthCalibration | through the ABI | 2.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 69x; at the call floor |
| XamNuiHudGetEngagedTrackingID | through the ABI | 2.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 71x; at the call floor |
| XamNuiHudGetInitializeFlags | through the ABI | 2.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; at the call floor |
| XamNuiHudGetVersions | through the ABI | 5.6 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; the call's own work above the floor |
| XamNuiHudIsEnabled | through the ABI | 2.4 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 52x; at the call floor |
| XamNuiHudSetEngagedTrackingID | through the ABI | 4.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 49x; the call's own work above the floor |
| XamNuiIdentityAbort | through the ABI | 2.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 52x; at the call floor |
| XamNuiIdentityEnrollForSignIn | through the ABI | 2.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 33x; at the call floor |
| XamNuiIdentityGetSessionId | through the ABI | 4.5 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; the call's own work above the floor |
| XamNuiIsChatMicEnabled | through the ABI | 2.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; at the call floor |
| XamNuiIsDeviceReady | through the ABI | 2.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 48x; at the call floor |
| XamNuiPlayerEngagementUpdate | through the ABI | 2.5 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 66x; at the call floor |
| XamNuiSkeletonGetBestSkeletonIndex | through the ABI | 1.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 35x; at the call floor |
| XamProfileClose (not mounted) | through the ABI | 19.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 54x; the call's own work above the floor |
| XamProfileCreate | through the ABI | 4.5 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 56x; the call's own work above the floor |
| XamProfileCreateEnumerator (+ NtClose) | through the ABI | 96.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 54x; the call's own work above the floor |
| XamProfileEnumerate (at the end) | through the ABI | 14.7 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 46x; the call's own work above the floor |
| XamProfileFindAccount | through the ABI | 21.7 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 50x; the call's own work above the floor |
| XamProfileGetCreationStatus | through the ABI | 6.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 70x; the call's own work above the floor |
| XamProfileGetLiveLegalLocale | through the ABI | 27.6 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 54x; the call's own work above the floor |
| XamProfileLoadAccountInfo | through the ABI | 12.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 47x; the call's own work above the floor |
| XamProfileOpen (mounted again) | through the ABI | 110.7 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 50x; the call's own work above the floor |
| XamProfileOpen + XamProfileClose (mounted, unmounted) | through the ABI | 757.7 | 4.10 | 2 ABI calls x 2.05 ns floor; ceiling 45x; the call's own work above the floor |
| XampWebInstrumentationSetProfileCounts | through the ABI | 2.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 56x; at the call floor |
| XampXAuthGetTitleBuffer | through the ABI | 2.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; at the call floor |
| XampXAuthShutdown | through the ABI | 2.4 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 55x; at the call floor |
| XampXAuthStartup | through the ABI | 4.5 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 56x; the call's own work above the floor |
| XamQueryLiveHiveA | through the ABI | 4.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| XamReadString | through the ABI | 7.5 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 71x; the call's own work above the floor |
| XamReadTile | through the ABI | 4.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| XamReadTileEx | through the ABI | 7.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 54x; the call's own work above the floor |
| XamSetActiveDashAppInfo | through the ABI | 4.9 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 55x; the call's own work above the floor |
| XamSetCountry (the same) | through the ABI | 2.9 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; at the call floor |
| XamSetDashContext | through the ABI | 5.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 52x; the call's own work above the floor |
| XamSetDvrStorage | through the ABI | 1.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; at the call floor |
| XamShowCreateProfileUI (no listener) | through the ABI | 6.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 54x; the call's own work above the floor |
| XamShowCreateProfileUIEx (no listener) | through the ABI | 6.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 50x; the call's own work above the floor |
| XamShowEditProfileUI (no listener) | through the ABI | 6.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 50x; the call's own work above the floor |
| XamShowForcedNameChangeUI (no listener) | through the ABI | 5.9 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 69x; the call's own work above the floor |
| XamShowGamerCardUI (no listener) | through the ABI | 5.5 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 51x; the call's own work above the floor |
| XamShowGoldUpgradeUI | through the ABI | 1.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; at the call floor |
| XamShowMarketplaceUIEx | through the ABI | 7.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 70x; the call's own work above the floor |
| XamShowMultiplayerUpgradeUI | through the ABI | 3.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 68x; the call's own work above the floor |
| XamShowNuiDeviceSelectorUI | through the ABI | 2.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 54x; at the call floor |
| XamShowNuiDirtyDiscErrorUI | through the ABI | 2.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 51x; at the call floor |
| XamShowNuiGuideUI | through the ABI | 2.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 45x; at the call floor |
| XamShowNuiHardwareRequiredUI | through the ABI | 4.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 68x; the call's own work above the floor |
| XamShowNuiMessageBoxUI | through the ABI | 2.4 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 72x; at the call floor |
| XamShowNuiSigninUI | through the ABI | 2.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 49x; at the call floor |
| XamShowSigninUIEx | through the ABI | 5.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| XamUpdateGetBaseSystemVersion | through the ABI | 2.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; at the call floor |
| XamUpdateGetCurrentSystemVersion | through the ABI | 2.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 68x; at the call floor |
| XamUserCreateTitlesPlayedEnumerator (+ NtClose) | through the ABI | 57.6 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 35x; the call's own work above the floor |
| XamUserGetCachedUserFlags | through the ABI | 8.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 48x; the call's own work above the floor |
| XamUserGetIndexFromXUID | through the ABI | 5.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 56x; the call's own work above the floor |
| XamUserGetOnlineLanguageFromXUID | through the ABI | 3.4 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 72x; the call's own work above the floor |
| XamUserGetSubscriptionType | through the ABI | 6.7 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 72x; the call's own work above the floor |
| XamUserGetUserFlags | through the ABI | 8.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 72x; the call's own work above the floor |
| XamUserGetUserFlagsFromXUID | through the ABI | 6.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 61x; the call's own work above the floor |
| XamUserGetUserTenure | through the ABI | 5.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 70x; the call's own work above the floor |
| XamUserIsGuest | through the ABI | 2.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 35x; at the call floor |
| XamUserIsParentalControlled | through the ABI | 2.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 54x; at the call floor |
| XamUserIsUnsafeProgrammingAllowed | through the ABI | 4.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 40x; the call's own work above the floor |
| XamUserLogon | through the ABI | 4.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| XamUserLogonEx | through the ABI | 3.9 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 33x; the call's own work above the floor |
| XamUserNuiEnableBiometric | through the ABI | 2.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; at the call floor |
| XamUserNuiGetUserIndex | through the ABI | 1.9 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; at the call floor |
| XamUserNuiGetUserIndexForBind | through the ABI | 2.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 50x; at the call floor |
| XamUserNuiGetUserIndexForSignin | through the ABI | 4.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| XamUserReadUserPreference | through the ABI | 4.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| XamUserWriteUserPreference | through the ABI | 5.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| XamVoiceGetMicArrayStatus | through the ABI | 1.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 35x; at the call floor |
| XamXStudioRequest | through the ABI | 1.9 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; at the call floor |
| XapiFormatTimeOut | through the ABI | 3.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 50x; the call's own work above the floor |
| XapipGetLocale | through the ABI | 18.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 74x; the call's own work above the floor |
| XAutomationpUnbindController | through the ABI | 2.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 70x; at the call floor |
| XeCryptBnDwLePkcs1Format (256 B) | through the ABI | 13.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 47x; the call's own work above the floor |
| XeCryptBnQw_Copy (16 words) | through the ABI | 6.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 73x; the call's own work above the floor |
| XeCryptBnQwBeSigFormat | through the ABI | 837.9 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 74x; the call's own work above the floor |
| XeCryptBnQwNeModInv | through the ABI | 4.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 71x; the call's own work above the floor |
| XeCryptBnQwNeModMul (16 words) | through the ABI | 679.7 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 70x; the call's own work above the floor |
| XeCryptDesCbc | through the ABI | 2881.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; the call's own work above the floor |
| XeCryptDesEcb | through the ABI | 94.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 54x; the call's own work above the floor |
| XeCryptDesKey | through the ABI | 71.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 54x; the call's own work above the floor |
| XeCryptHmacMd5 | through the ABI | 562.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 55x; the call's own work above the floor |
| XeCryptHmacShaFinal | through the ABI | 93.4 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 70x; the call's own work above the floor |
| XeCryptHmacShaInit | through the ABI | 18.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 70x; the call's own work above the floor |
| XeCryptHmacShaUpdate | through the ABI | 115.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; the call's own work above the floor |
| XeCryptHmacShaVerify | through the ABI | 199.5 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; the call's own work above the floor |
| XeCryptMd5 | through the ABI | 464.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 56x; the call's own work above the floor |
| XeCryptMd5Final | through the ABI | 105.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 49x; the call's own work above the floor |
| XeCryptMd5Init | through the ABI | 4.1 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 71x; the call's own work above the floor |
| XeCryptMd5Update | through the ABI | 371.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 54x; the call's own work above the floor |
| XeCryptSha256 | through the ABI | 166.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 52x; the call's own work above the floor |
| XeCryptSha512Final | through the ABI | 214.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 55x; the call's own work above the floor |
| XeCryptSha512Init | through the ABI | 4.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| XeCryptSha512Update (256 B) | through the ABI | 343.2 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 34x; the call's own work above the floor |
| XeKeysGetConsoleID | through the ABI | 4.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 74x; the call's own work above the floor |
| XeKeysGetConsoleType | through the ABI | 3.8 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 46x; the call's own work above the floor |
| XeKeysGetKeyProperties | through the ABI | 3.5 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 57x; the call's own work above the floor |
| XexLoadExecutable (not loaded) | through the ABI | 37.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 53x; the call's own work above the floor |
| XexLoadImageFromMemory (not loaded) | through the ABI | 37.9 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 51x; the call's own work above the floor |
| XGetAudioFlags | through the ABI | 3.3 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 46x; the call's own work above the floor |
| XGetOverlappedExtendedError | through the ABI | 4.7 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 52x; the call's own work above the floor |
| XNotifyBroadcast (no listener) | through the ABI | 5.6 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 69x; the call's own work above the floor |
| XNotifyQueueUI | through the ABI | 2.0 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 33x; at the call floor |
| XTLGetLanguageV2 | through the ABI | 4.5 | 2.05 | 1 ABI call x 2.05 ns floor; ceiling 50x; the call's own work above the floor |
