/**
 * @file WorldTransitionDef.h
 * @brief 월드로 가는 전환 하나(`*.worlds.xml` 의 `<Transition>` 한 줄, `WorldCatalog`)입니다 — 나가는 연출 · 도착할 곳 · 도착 연출 · 조건.
 * @details 언리얼은 레벨 시퀀스 · `SeamlessTravel` · 카메라 페이드를 레벨 블루프린트에서, 유니티는 타임라인과 씬 로드 코드에서 손으로 잇는다. 여기서는 한 줄이 다 적고
 *          포탈(`TeleportTriggerComponent`)과 행동(`world.transition`)은 id 만 가리킨다. 옮기는 일은 `WorldSubsystem` 의 이동을 그대로 쓴다.
 * @code
 *     <!-- 광산으로 내려가기: 문이 열리는 시퀀스 뒤에 검은 판이 덮고, 처음 도착했을 때만 둘러보는 시퀀스를 튼다 -->
 *     <Transition id="to_mine" from="town" to="mine" entrance="gate" when="flag(hasPickaxe)" once="sawMine">
 *       <Exit sequence="MineDoorOpen" camera="door_close">
 *         <Effect type="Wipe" duration="0.5"/>
 *       </Exit>
 *       <Arrive sequence="MineOverview"/>
 *     </Transition>
 * @endcode
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/Gameplay/Behavior/FlagName.h"

#include "Game/Framework/Runtime/Base/Flow/ScreenEffectDef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;

    struct CameraPresetDef;
    struct WorldDef;

    /** @brief 전환의 한쪽(나가기 · 도착) 연출입니다. 적지 않은 칸은 하지 않는다. */
    REFLECT()
    struct SW_GAME_API WorldTransitionStepDef
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _sequence{}; ///< 틀 시퀀스를 든 오브젝트의 이름(`SequencePlayerComponent`) — 나가기는 떠나는 월드의, 도착은 도착 월드의 씬에 있다. 있는지는 쿠킹이 본다
        PROPERTY( Name = "camera" )
        CatalogKey<CameraPresetDef> _cameraPreset{}; ///< 카메라 프리셋(거리 · 블렌드 · 후처리) — 나가기는 씬을 떠날 때까지만 걸고, 도착은 도착한 뒤의 시점으로 고른다
        PROPERTY( Name = "Effect" )
        optional<ScreenEffectDef> _effect{}; ///< 화면 효과. 없으면 기본 페이드다
    };

    /** @brief 로딩 화면 없이 걸어서 넘어가는 전환의 값입니다. 링크(`SceneLinkComponent`)가 있는 포탈만 쓴다 — 두 월드를 함께 올리므로 메모리를 두 벌 쓴다. */
    REFLECT()
    struct SW_GAME_API WorldTransitionSeamlessDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Units = m )
        float32 _preloadDistance{ 30.0f }; ///< 카메라가 이 거리에 들면 너머를 읽기 시작한다. 여는 거리와 내리는 거리는 링크의 비율대로 따라간다
        PROPERTY( Name = "seeThrough" )
        bool _bSeeThrough{ true }; ///< 건너기 전에 너머가 보인다
    };

    /** @brief 월드로 가는 전환 하나입니다. `WorldCatalog` 가 읽고, 시퀀스 오브젝트는 쿠킹이 봅니다(`WorldDef::validateSceneObject`). */
    REFLECT()
    struct SW_GAME_API WorldTransitionDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{}; ///< 게임이 싣는 팩 전체에서 하나뿐인 id
        PROPERTY( Required )
        CatalogKey<WorldDef> _to{}; ///< 도착할 월드
        PROPERTY()
        hashed_string _entrance{}; ///< 도착할 입구. 비면 그 씬의 플레이어 자리(전에 떠난 곳이면 떠날 때 자리)
        PROPERTY()
        CatalogKey<WorldDef> _from{}; ///< 떠나는 월드. 비면 어디서나 쓴다
        PROPERTY( Name = "fromEntrance" )
        hashed_string _fromEntrance{}; ///< 되돌아올 때 설 `_from` 의 입구(`twoWay` 만)
        PROPERTY( Name = "twoWay" )
        bool _bTwoWay{ false }; ///< 도착 월드에서 부르면 `_from` 으로 되돌아간다. 연출은 방향마다 다르므로 화면 효과만 함께 쓰고, 시퀀스 · 카메라가 필요하면 두 줄로 적는다
        PROPERTY( Name = "keepVelocity" )
        bool _bKeepVelocity{ true }; ///< 속도를 지킨다 — 달리던 쪽과 입구가 바라보는 쪽의 차이만큼 돌려, 달려 들어가면 달려 나온다. 거짓이면 멈춰 선다
        PROPERTY( Name = "keepMusic" )
        bool _bKeepMusic{ true }; ///< 음악이 이어진다(도착한 곳이 제 음악을 틀면 그것으로 넘어간다). 거짓이면 화면이 덮일 때 끈다
        PROPERTY( FlagUse = "ReadSet" )
        FlagName _once{}; ///< 도착 시퀀스를 한 번만 튼다 — 이 플래그(범위는 `World`)가 꺼져 있을 때만 틀고 켠다
        PROPERTY( Name = "when" )
        string        _when{};      ///< 쓸 조건 식(떠나는 씬의 진행 플래그로 본다). 비면 늘 쓴다. 되돌아가는 길은 막지 않는다 — 들어간 곳에 갇히지 않게 한다
        ConditionExpr _condition{}; ///< 읽을 때 `_when` 을 컴파일한 식
        PROPERTY( Name = "Exit" )
        optional<WorldTransitionStepDef> _exit{}; ///< 나가는 연출
        PROPERTY( Name = "Arrive" )
        optional<WorldTransitionStepDef> _arrive{}; ///< 도착 연출
        PROPERTY( Name = "Seamless" )
        optional<WorldTransitionSeamlessDef> _seamless{}; ///< 있으면 로딩 화면 없이 걸어서 넘어간다. 빈 원소(`<Seamless/>`)는 적지 않은 것으로 읽히므로 칸을 하나는 적는다. 로딩 화면을 쓰는 전환의 미리 읽기는 월드의 `neighbors` 가 한다

        /** @brief 나갈 때 화면을 덮는 효과입니다. */
        [[nodiscard]] ScreenEffectDef getCoverEffect() const { return _exit.has_value() && _exit->_effect.has_value() ? *_exit->_effect : ScreenEffectDef{}; }
        /** @brief 도착해 화면을 드러내는 효과입니다. */
        [[nodiscard]] ScreenEffectDef getRevealEffect() const { return _arrive.has_value() && _arrive->_effect.has_value() ? *_arrive->_effect : ScreenEffectDef{}; }

        /** @brief 글만 보고 아는 조합(양방향의 떠나는 쪽 · 한 번만의 시퀀스 · 끊김 없는 전환이 못 쓰는 칸)을 봅니다. 틀린 것마다 @p context 에 오류를 적고 하나라도 있으면 false 입니다. */
        [[nodiscard]] bool validateProperties( ValidationContext& context ) const;
        /**
         * @brief 가리키는 월드 @p to · @p pFrom 을 읽어야 아는 조합(없는 입구 · 얹을 수 없는 월드로 걸어서 넘어가기)을 봅니다.
         * @param pFrom 떠나는 월드입니다. `_from` 이 비면 nullptr 입니다.
         * @return 틀린 것마다 @p context 에 오류를 적고 하나라도 있으면 false 입니다.
         */
        [[nodiscard]] bool validateWorlds( const WorldDef& to, const WorldDef* pFrom, ValidationContext& context ) const;
    };
} // namespace sw
