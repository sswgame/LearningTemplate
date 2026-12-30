/**
 * @file AutomationStepParams.h
 * @brief 엔진 시나리오 단계의 인자 스키마입니다 — 받는 속성 · 필수 · 범위 · 기본값이 `PROPERTY` 한 곳에 있습니다(`AutomationStep::readProperties`).
 * @details 언리얼 자동화 스펙의 `USTRUCT` 인자와 같은 자리입니다. 칸 사이 의미 검사(`.png` 끝 · 등록된 명령 이름)만 단계의 검사 함수가 손으로 합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Time/Duration.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Gameplay/Sequencer/SequencePlayerComponent.h"
#include "Engine/Platform/Input/IInputDevice.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 파일 하나를 쓰는 단계(`CaptureWindow` · `EndFrameStats` · `DumpUILayout`)의 인자입니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationFileStepParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _file{};
    };

    /** @brief `DevCommand` 가 기대하는 명령 결과입니다. 거절을 확인하는 단계는 `Failed` 를 적는다(답 글을 찾지 않는다). */
    ENUM()
    enum class AutomationDevCommandResult : uint8
    {
        Succeeded,
        Failed,
    };

    /** @brief `DevCommand` 의 인자입니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationDevCommandParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _line{};
        PROPERTY( Tooltip = "Result the command must give; Failed checks a refusal" )
        AutomationDevCommandResult _expect{ AutomationDevCommandResult::Succeeded };
    };

    /** @brief `Action` 의 인자입니다. 누르는 길이와 간격은 프레임 또는 초 둘 중 하나로 적습니다(적지 않은 칸은 비어 있다). */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationActionParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name{};
        PROPERTY()
        optional<uint32> _hold{};
        PROPERTY( Min = 0, Units = s )
        optional<Duration> _holdTime{};
        PROPERTY()
        optional<uint32> _interval{};
        PROPERTY( Min = 0, Units = s )
        optional<Duration> _intervalTime{};
        PROPERTY()
        uint32 _count{ 1 };
        PROPERTY()
        optional<InputDeviceType> _device{};
    };

    /** @brief `RebuildModule` 의 인자입니다. 다시 지을 모듈 타깃(실린 모듈 이름)과 판(`Config/Dev/DevConfig.json:_moduleRebuildVariants` 의 이름, 비우면 지금 소스 그대로 다시 짓는다). */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationRebuildModuleParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name{};
        PROPERTY()
        string _variant{};
    };

    /** @brief 폰을 `frames` 틱 동안 모는 단계(`_bDrivesPawn`)의 칸입니다. 시나리오 읽기가 같은 폰의 다음 단계를 뒤 프레임으로 넘길 때 이 칸을 읽는다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationPawnDriveParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _pawn{};
        PROPERTY( Min = 1, Max = 36000 )
        uint32 _frames{ 1 }; ///< 의도 목록을 이 수만큼 한 번에 만든다. 상한(60 Hz 로 10 분)이 없으면 오타가 수백 GB 할당으로 멈춘다
    };

    /**
     * @brief 판정이 백엔드에 달릴 수 있는 에디터 단계의 칸입니다 — true 면 백엔드 나누기가 모든 백엔드에서 그 시나리오를 돕니다(`AutomationPerBackend`).
     * @details 패널 · 글자만 찍은 캡처는 적지 않는다. 자체 테스트(`EditorSelfTestParams`)는 같은 이름의 필수 칸을 따로 갖는다.
     */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationEveryBackendParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "everyBackend" )
        optional<bool> _bEveryBackend{};
    };

    /** @brief 인자가 없는 단계의 스키마입니다 — 적힌 속성은 모두 오타입니다. */
    REFLECT()
    struct SW_DEV_ENGINE_API AutomationNoParams
    {
        REFLECT_BODY();
    };
} // namespace sw
