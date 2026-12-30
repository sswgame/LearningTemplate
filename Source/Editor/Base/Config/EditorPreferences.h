/**
 * @file EditorPreferences.h
 * @brief 에디터 환경설정 섹션의 값 형식입니다(General, Viewport, Play, Content Browser, Diagnostics, Multiplayer Sync). 테마(Appearance)는 `EditorAppearanceConfig` 입니다.
 * @details 기본 섹션의 등록은 `EditorPreferences.cpp`, Diagnostics 는 값을 Core 에 입히는 `EditorAssertDevCommands.cpp`, Multiplayer Sync 의 등록은 그 탭(`MultiplayerSyncTab.cpp`)이
 *          `EditorPreferencesAutoRegister` 로 한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Radians.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Serialization/Reference/DataPath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    /** @brief 일반 — 시작 · 외부 도구. */
    REFLECT()
    struct EditorGeneralPreferences
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Scene opened when the editor starts (empty: the game's first scene). -gv_editorStartupScene wins when given" )
        DataPath _startupScene;

        PROPERTY( Tooltip = "Command that opens a log line in an IDE ({file}, {line}). Empty: VS Code (code -g)" )
        string _ideOpenCommand{};

        PROPERTY( Min = 0.0, Max = 3.0, Tooltip = "Editor UI scale. 0 follows the monitor DPI. -gv_editorUiScale wins when given" )
        float32 _uiScale{ 0.0f };
    };

    /** @brief 뷰포트 — 새 뷰포트의 기본값입니다(이미 연 뷰포트는 툴바에서 바꿉니다). */
    REFLECT()
    struct EditorViewportPreferences
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.1, Max = 100.0, Tooltip = "Editor camera fly speed (m/s)" )
        float32 _cameraSpeed{ 5.0f };

        PROPERTY( Min = 0.01, Tooltip = "Translate snap step (m)" )
        float32 _gridSnapValue{ 1.0f };

        PROPERTY( Min = 1.0, Max = 90.0, Tooltip = "Rotate snap step" )
        Radians _rotationSnapValue{ Radians::fromDegrees( 15.0f ) };

        PROPERTY( Min = 0.01, Tooltip = "Scale snap step" )
        float32 _scaleSnapValue{ 0.1f };

        // 기본은 끈다. 첫 화면에서 HUD 상자가 씬을 가리지 않게 한다(언리얼 · 유니티 · Godot 의 뷰포트 통계도 기본은 꺼져 있다).
        PROPERTY( Tooltip = "Show the Debug HUD box (the same sections as the game HUD) in new scene views" )
        bool _bShowHUD{ false };

        PROPERTY( Tooltip = "Show the viewport grid" )
        bool _bShowGrid{ true };

        PROPERTY( Tooltip = "Show the orientation cube" )
        bool _bShowOrientationCube{ true };

        // 지평선 근처의 바닥 평면 교점이 수 km 밖에 놓이지 않게 한다. 언리얼도 커서 아래 표면이 없으면 놓지 않는다.
        PROPERTY( Min = 1.0, Max = 100000.0, Tooltip = "Farthest surface (m) an asset dragged into the scene view is placed on - beyond it nothing is placed" )
        float32 _placementMaxDistance{ 500.0f };

        // 하우징 · 건설 게임처럼 놓기 전에 돌린다(언리얼 · 유니티는 놓은 뒤 기즈모) — 기본은 직각 걸음이라 벽 · 상자를 격자에 맞춰 놓는다.
        PROPERTY( Min = 1.0, Max = 180.0, Tooltip = "Rotation step of the rotate keys while an asset is dragged over the scene view (before it is placed)" )
        Radians _placementRotateStep{ Radians::fromRadians( MathUtil::kHalfPi ) };
    };

    /** @brief 플레이 — 플레이 옵션(메뉴 Play · 게임 뷰 툴바)입니다. */
    REFLECT()
    struct EditorPlayPreferences
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Maximize the game view while playing (restored on Stop). Simulate keeps the layout" )
        bool _bMaximizeOnPlay{ false };

        PROPERTY( Tooltip = "Extra command line for Play in New Window (for example -dx12)" )
        string _standaloneArguments{};
    };

    /** @brief 멀티플레이 창 Sync 탭 — 클라이언트에게 물은 질의의 기다림 상한입니다. */
    REFLECT()
    struct EditorSyncPreferences
    {
        REFLECT_BODY();

        PROPERTY( Min = 1.0, Tooltip = "Seconds the Sync tab waits for a client's answer before it shows a timeout error (a client answers an invalid question with an error line, which is never counted as an answer)", Units = s )
        Duration _clientReplyTimeout{ Duration::fromSeconds( 10 ) };
    };
} // namespace sw::editor
