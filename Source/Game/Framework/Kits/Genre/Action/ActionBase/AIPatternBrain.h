/**
 * @file AIPatternBrain.h
 * @brief 적 · 보스 패턴을 실행합니다. 데이터로 적은 간단한 상태 기계(`AIPatternDef`)를 프레임 단위로 돌립니다. 시간이 다 되면 다음 상태로 가고, 플레이어가 가까우면 `onNear` 상태로, 맞으면 `onHit` 상태(경직)로 갑니다.
 *        상태마다 이동, 근접 판정, 들어설 때 한 발 쏘기를 정할 수 있습니다.
 * @details 순찰, 조준, 사격, 쉬기로 이어지는 플랫포머의 졸개와 보스 패턴은 이것으로 충분하다. 난수가 없고 프레임으로만 진행하므로 결정적이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/ActionBase/AIPatternDef.h"
#include "Game/Framework/Runtime/Base/GameData/GameCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;

    /**
     * @class AIPatternBrain
     * @brief 적 하나의 패턴 진행 상태입니다. 정의는 빌려 씁니다.
     * @details `Abstract`: 카탈로그를 빌려야 서므로 리플렉션이 만들지 않는다(`$ctor` 를 내지 않는다).
     */
    REFLECT( Abstract )
    class SW_KIT_BASE_API AIPatternBrain
    {
    public:
        /** @brief 이번 프레임에 적이 할 일입니다. */
        struct Action
        {
            float32 _moveX{ 0.0f };       ///< −1..1(바라보는 쪽을 곱한 값)
            float32 _fireSpeed{ 0.0f };   ///< 쏠 때의 탄속
            uint8   _bFire{ SW_FALSE };   ///< 이번 프레임에 한 발 쏜다
            uint8   _bAttack{ SW_FALSE }; ///< 근접 판정이 켜져 있다
            uint8   _bStateChanged{ SW_FALSE };
        };

        REFLECT_BODY();

        /** @brief 패턴을 찾을 카탈로그를 빌려 만듭니다(패턴은 `initialize` 로 정한다). 기본 생성자가 없다: 카탈로그 없는 두뇌를 형식으로 만들 수 없으므로 읽기가 널을 검사하지 않는다. 카탈로그는 이 객체보다 오래 산다. */
        explicit AIPatternBrain( const GameCatalog<AIPatternDef>& catalog );

        /** @brief 패턴을 설정하고 시작 상태로 갑니다. 패턴이 없거나 시작 상태(`_start`)가 상태 목록에 없으면 false 를 반환하고 패턴 없는 상태가 됩니다. */
        [[nodiscard]] bool initialize( const AIPatternDef& pattern, int32 facing = 1 );
        /**
         * @brief 한 프레임 진행합니다. 먼저 가까움(`onNear`)을 보고 그다음 시간(`next`)을 확인해 상태를 바꾼 뒤, 이번 프레임에 할 일을 정합니다.
         * @param playerDistance 플레이어까지의 거리(가까움 판정에 쓴다)
         */
        Action advanceFrame( float32 playerDistance );
        /**
         * @brief @p action 대로 한 걸음(@p distance) 걸을 x 이동량입니다. 바라보는 쪽으로 다가갈 때는 플레이어(@p playerOffsetX = 플레이어 x − 적 x)를 지나치지 않는다.
         * @details 지나치면 다음 프레임에 돌아서 제자리에서 떤다. x 가 같으면(머리 위의 플레이어) 다가가는 이동은 0 이다. 물러나는 이동은 그대로다.
         */
        [[nodiscard]] float32 computeWalkDelta( const Action& action, float32 distance, float32 playerOffsetX ) const;
        /** @brief 맞았음을 알립니다. 지금 상태에 `onHit` 이 있으면 다음 프레임부터 그 상태로 갑니다. 상태가 바뀌었으면 true 를 반환합니다. */
        bool notifyHit();
        /**
         * @brief 남은 체력 비율 @p healthRatio 로 보스 단계를 넘깁니다. 아직 들어서지 않은 단계 중 `below` 가 비율 이상인 가장 뒤 단계의 시작 상태로 갑니다.
         *        들어선 단계로는 다시 가지 않습니다. 넘어갔으면 true 입니다.
         */
        bool  enterPhase( float32 healthRatio );
        int32 getPhaseCount() const { return _phaseCount; }
        void  setFacing( int32 facing ) { _facing = facing < 0 ? -1 : 1; }

        const hashed_string& getStateID() const;
        int32                getFacing() const { return _facing; }

        /**
         * @brief 패턴 id, 상태 id, 상태 안의 프레임, 바라보는 쪽, 들어선 프레임 표시를 씁니다. 패턴 정의는 카탈로그의 것이라 id 만 싣습니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 패턴은 생성 때 받은 카탈로그에서 id 로 찾습니다. 없는 패턴이나 상태이거나, 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        void                     enterState( int32 stateIndex );
        const AIPatternStateDef* getState() const;

    private:
        const AIPatternDef*              _pPattern;
        const GameCatalog<AIPatternDef>* _pCatalog; ///< `readState` 가 패턴을 찾는 카탈로그(빌려 온 것)
        PROPERTY( CustomSave )
        optional<int32> _stateIndex; ///< 패턴의 지금 상태(비면 상태가 없다). 상태는 id 로 저장한다(`serializeState`)
        PROPERTY( RuntimeState, Min = 0 )
        int32 _phaseCount{ 0 }; ///< 들어선 보스 단계 수
        PROPERTY( RuntimeState, Min = 0 )
        int32 _stateFrame{ 0 }; ///< 지금 상태에서 지난 프레임(들어선 프레임이 0)
        PROPERTY( RuntimeState, Min = -1, Max = 1 )
        int32 _facing{ 1 };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bEntered{ SW_FALSE }; ///< 이번 프레임에 상태에 들어섰다(한 번만 쏘기 위한 표시)
    };
} // namespace sw
