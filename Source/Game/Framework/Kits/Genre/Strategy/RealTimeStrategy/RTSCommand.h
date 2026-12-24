/**
 * @file RTSCommand.h
 * @brief 사람이 내리는 RTS 명령 하나를 값으로 담습니다. 화면이 월드에 바로 내리든 락스텝 입력으로 보내든 같은 값이 같은 길(`RTSSimulation::applyCommand`)로 들어갑니다.
 * @details - 락스텝(`LockstepSession`)은 틱마다 플레이어의 입력 바이트만 모두에게 나눈다. 명령을 값으로 두면 보낸 쪽 · 받은 쪽이 같은 틱에 같은 명령을 같은 순서로 적용해
 *            월드가 결정적으로 같다(스타크래프트 · 에이지 오브 엠파이어의 명령 스트림). 화면이 월드 함수를 바로 부르던 모양은 혼자 할 때만 맞았다.
 *          - 바이트는 `StateIO` 로 쓰고 읽는다. 머리(`kFormat`)가 첫 칸이라 다른 빌드의 입력은 거절된다. 유닛 id 는 슬롯 핸들의 묶은 값이다.
 *          - 적용은 명령을 낸 플레이어의 유닛에만 한다(`RTSSimulation::applyCommand` 가 주인을 본다). 망을 건너온 입력이 남의 유닛을 움직이지 못한다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSSimulation.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 명령 종류입니다. 바이트에 들어가므로 새 종류는 `Count` 앞에만 더하고 `RTSCommand::kFormat` 의 판을 올립니다. */
    ENUM()
    enum class RTSCommandKind : uint8
    {
        Smart = 0,   ///< 오른쪽 클릭 — 유닛마다 `issueSmart`(목표 유닛이 있으면 그것)
        GroupMove,   ///< 무리 이동 · 공격 이동(`issueGroupMove`)
        Hold,        ///< 유닛마다 `issueHold`
        Stop,        ///< 유닛마다 `issueStop`
        Build,       ///< 첫 유닛(일꾼)이 `_cell` 에 `_defID` 를 짓는다
        Train,       ///< 첫 유닛(건물)이 `_defID` 를 생산 대기열에 넣는다
        Rally,       ///< 건물마다 집결지를 `_target` 으로 둔다
        CancelTrain, ///< 첫 유닛(건물)이 생산 대기열의 마지막 한 줄을 취소하고 비용을 돌려받는다
        Launch,      ///< 초무기 건물마다 `_target` 을 친다
        Patrol,      ///< 유닛마다 지금 자리와 `_target` 을 오간다
        Stance,      ///< 유닛마다 태세를 `_stance` 로 둔다
        Unload,      ///< 건물 · 수송마다 태운 유닛을 내린다
        Gate,        ///< 성문마다 여닫는다
        Trade,       ///< 교역소마다 `_defID` 자원을 팔고 `_boughtResource` 를 산다
        Count,
    };

    /**
     * @struct RTSCommand
     * @brief 명령 하나입니다. 종류마다 쓰는 칸만 채웁니다.
     */
    struct SW_KIT_API RTSCommand
    {
        static constexpr FormatDesc kFormat{ "RTSC", 5 };
        static constexpr int32      kMaxUnitCount = 64; ///< 명령 하나가 담는 유닛 상한(락스텝 입력 한 틱 상한 `NetLockstepMessage::kMaxInputBytes` 안에 든다)

        vector<RTSUnitID> _listUnit{};
        float3            _target{};
        RTSUnitID         _targetID{};
        hashed_string     _defID{};          ///< Build 는 건물, Train 은 유닛 카탈로그 id, Trade 는 파는 자원
        hashed_string     _boughtResource{}; ///< Trade 가 사는 자원
        int2              _cell{ constant::invalid_index::kInt32, constant::invalid_index::kInt32 };
        RTSCommandKind    _kind{ RTSCommandKind::Smart };
        uint8             _bQueue{ SW_FALSE };              ///< 명령 대기열 뒤에 붙인다(쉬프트)
        uint8             _bAttackMove{ SW_FALSE };         ///< GroupMove 가 공격 이동이다
        uint8             _bFormation{ SW_FALSE };          ///< GroupMove 가 대형을 이룬다
        RTSStance         _stance{ RTSStance::Aggressive }; ///< Stance 가 둘 태세

        void serializeState( StateIO& io );

        /** @brief 명령 목록을 바이트 하나로 씁니다(판 번호 · 개수 · 명령들). 빈 목록도 판 번호와 개수 0 을 씁니다. 명령 하나가 유닛 상한(`kMaxUnitCount`)을 넘거나 쓰기가 실패하면 false 이고 @p outBytes 는 비어 있습니다. */
        [[nodiscard]] static bool writeList( const vector<RTSCommand>& listCommand, vector<uint8>& outBytes );
        /** @brief `writeList` 의 바이트를 읽습니다. 빈 바이트는 명령 없음(이탈한 플레이어의 빈 입력)입니다. 판이 다르거나 깨졌으면 false 이고 목록은 비어 있습니다. */
        [[nodiscard]] static bool readList( const vector<uint8>& bytes, vector<RTSCommand>& outListCommand );
    };
} // namespace sw
