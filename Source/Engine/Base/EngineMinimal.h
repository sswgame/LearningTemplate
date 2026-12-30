/**
 * @file EngineMinimal.h
 * @brief 엔진의 최소 공통 헤더입니다(CoreMinimal + EngineDefines). 에셋 헬퍼는 쓰는 파일이 직접 include 합니다.
 * @note 그래픽 · 미디어 API 헤더(`Engine/Base/EnginePlatformHeaders.h` — D3D11/12 · DXGI · D3DCompiler · Media Foundation ·
 *       XAudio2)는 넣지 않습니다. 이 헤더는 PCH 를 거쳐 엔진의 모든 TU 에 들어가므로, 넣으면 그 헤더들을 쓰지 않는 TU 1,600 여 개가
 *       `d3d12.h` 를 파싱합니다. 쓰는 파일이 `EnginePlatformHeaders.h` 를 직접 include 합니다.
 */
#pragma once
// Windows 의 OS 헤더(`Windows.h` · `DbgHelp.h` …)는 넣지 않는다 — 이 헤더는 PCH 를 거쳐 모든 TU 에 들어가 TU 마다 파싱 비용이 든다.
// Win32 · POSIX API 를 쓰는 `.cpp` 가 `Core/Base/PlatformOSHeaders.h` 를 직접 include 한다.
#include "Core/CoreMinimal.h"

#include "Engine/Base/EngineConstants.h"

#include "Foundation/Reflection/HasStaticType.h"        // 컴포넌트 · 오브젝트 · 직렬화 · 위젯 헤더의 캐스트가 모두 쓴다(Core 만 읽는다)
#include "Foundation/Reflection/ReflectionEnumMacros.h" // 열거형 표식은 어느 헤더에서나 쓴다(잎 헤더, include 없음)
