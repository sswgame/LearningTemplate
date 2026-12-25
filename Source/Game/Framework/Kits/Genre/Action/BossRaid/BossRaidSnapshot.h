/**
 * @file BossRaidSnapshot.h
 * @brief 레이드를 여러 사람이 할 때 선 위로 오가는 것입니다 — 호스트가 보내는 판(`BossRaidSnapshot`)과 원격 공격대원이 올리는 조작(`BossRaidMemberInput`).
 * @details 호스트의 판이 정본이다. 클라이언트는 받은 판을 세이브를 읽는 길로 덮고(`BossRaidGameModeComponent::applyHostSnapshot`) 규칙을 돌리지 않는다.
 *          바이트는 스키마 결합형(`LayoutSerializer`)이라 범위 밖 값 · 상한을 넘는 목록은 쓰기 · 읽기가 실패한다. 게임이 넷 메시지 본문으로 싣는다(허브 `HubMatchNetMessage`).
 *          필드 순서가 와이어 형식이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 호스트가 연결마다 보내는 판입니다. 상태 바이트는 디렉터가 세이브에 쓰는 판 상태 그대로다(준비 화면 · 편성 · 관문 · 보스 · 공격대). */
    REFLECT()
    struct SW_KIT_API BossRaidSnapshot
    {
        REFLECT_BODY();
        static constexpr uint32 kMaxStateBytes = 16384; ///< 공격대 넷과 보스의 상태는 몇 KB 다. 넘으면 보내지 않는다
        static constexpr int32  kNoMember      = 4;     ///< 받는 연결이 맡은 공격대원이 없다(= `BossRaidEncounter::kPartySize`, 구경만 한다)

        PROPERTY()
        uint32 _tick{ 0 }; ///< 호스트가 보낸 차례(1 부터)
        PROPERTY()
        uint32 _serverTick{ 0 }; ///< 보낸 때의 월드 서버 틱(`SceneNetContextSubsystem::getServerTick`). 받은 쪽이 이 시각으로 공격대 · 보스 자리를 잇는다
        PROPERTY( Min = 0, Max = 4 )
        int32 _localMember{ kNoMember }; ///< 받는 연결이 맡은 공격대원 번호. 0 은 호스트라 원격은 1 부터 받는다
        PROPERTY( MaxCount = kNoMember )
        vector<uint32> _listInputAck{}; ///< 공격대원마다 그 자리가 치른 예측 틱(`NetInputAck::computeTick`, 0 은 원격 입력을 받지 않은 자리)
        PROPERTY( MaxCount = kMaxStateBytes, Min = 0, Max = 255 )
        vector<uint8> _stateBytes{};
    };

    /**
     * @brief 원격 공격대원이 호스트에 올리는 조작입니다. 축은 지금 값, 누름은 지난 번 보낸 뒤 눌린 것입니다.
     * @details 어느 공격대원인지는 싣지 않는다 — 호스트가 연결로 정한다. 칸 번호는 0 이 "없음" 이고 1 부터가 칸이다(음수를 싣지 않는다).
     */
    REFLECT()
    struct BossRaidMemberInput
    {
        REFLECT_BODY();
        static constexpr uint8   kMaxSkill  = 16;
        static constexpr uint8   kMaxItem   = 3;
        static constexpr float32 kStickStep = 0.05f; ///< `_moveX` · `_moveY` 의 `Step`

        PROPERTY()
        uint32 _tick{ 0 }; ///< 보낸 때의 예측 틱(`NetSelfPose::getTick`). 호스트는 자리와 함께 돌려주기만 한다
        PROPERTY( Step = 0.05, Min = -1, Max = 1 )
        float32 _moveX{ 0.0f };
        PROPERTY( Step = 0.05, Min = -1, Max = 1 )
        float32 _moveY{ 0.0f };
        PROPERTY( Min = 0, Max = 16 )
        uint8 _skill{ 0 }; ///< 스킬 칸 + 1
        PROPERTY( Min = 0, Max = 3 )
        uint8 _item{ 0 }; ///< 아이템 칸 + 1(1 물약, 2 섬광 수류탄, 3 폭탄)
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bIdentity{ SW_FALSE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bSummon{ SW_FALSE };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bAutoPlay{ SW_FALSE }; ///< 보낸 쪽이 자동 플레이다 — 호스트의 동료 판단이 그 자리를 몬다

        /** @brief 호스트가 받을 이동입니다(양자화한 축). 자기 몸 예측이 호스트와 같은 값으로 걷습니다. */
        float2 computeMove() const { return float2{ MathUtil::round( _moveX / kStickStep ) * kStickStep, MathUtil::round( _moveY / kStickStep ) * kStickStep }; }
        /** @brief 두 조작이 같은 것을 시키면 true 입니다(축은 양자화한 값으로 견준다 — 호스트가 받는 값이 같으면 같다. 예측 틱은 보지 않는다). 보낼지 가릴 때 씁니다. */
        bool isSameAs( const BossRaidMemberInput& other ) const
        {
            const bool bSameX     = MathUtil::roundToInt<int32>( _moveX / kStickStep ) == MathUtil::roundToInt<int32>( other._moveX / kStickStep );
            const bool bSameY     = MathUtil::roundToInt<int32>( _moveY / kStickStep ) == MathUtil::roundToInt<int32>( other._moveY / kStickStep );
            const bool bSamePress = _skill == other._skill && _item == other._item && _bIdentity == other._bIdentity && _bSummon == other._bSummon;
            return bSameX && bSameY && bSamePress && _bAutoPlay == other._bAutoPlay;
        }
        /** @brief 한 번짜리 누름이 있으면 true 입니다. */
        bool hasPress() const { return _skill != 0 || _item != 0 || _bIdentity == SW_TRUE || _bSummon == SW_TRUE; }
    };
} // namespace sw
