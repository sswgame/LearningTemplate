/**
 * @file AdminKitConfig.h
 * @brief GM 키트의 서버 설정입니다(`_mapKit` 의 `admin` 객체).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Kits/Feature/Online/Admin/Runtime/AdminProtocol.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 레코드가 없을 때만 넣는 첫 관리자 하나입니다. */
    REFLECT()
    struct AdminSeedEntry
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 1 )
        int64 _accountID{ 0 };
        PROPERTY( Required )
        AdminRole _role{ AdminRole::None };
    };

    /** @brief GM 키트의 서버 설정입니다. */
    REFLECT()
    struct AdminKitConfig
    {
        REFLECT_BODY();
        PROPERTY()
        vector<AdminSeedEntry> _listSeedAdmin{};
        /** @brief Support 가 걸 수 있는 채팅 금지의 최대 일수입니다(감사 O-16). */
        PROPERTY( Required, Min = 1, Max = 3650 )
        int32 _supportMaxSanctionDays{ 0 };
        /** @brief Operator 가 걸 수 있는 채팅 금지 · 정지의 최대 일수입니다. 영구 정지와 그보다 긴 제재는 Super 의 일이다. */
        PROPERTY( Required, Min = 1, Max = 3650 )
        int32 _operatorMaxSanctionDays{ 0 };
        /** @brief Operator 가 걸 수 있는 매칭 제한의 최대 시간입니다. 그보다 긴 제한은 Super 의 일이다. */
        PROPERTY( Required, Min = 1, Max = 87600 )
        int32 _operatorMaxMatchBanHours{ 0 };
        /** @brief 제재 종류별로 걸거나 풀 수 있는 가장 낮은 등급입니다(Support 이상). */
        PROPERTY( Required )
        AdminRole _chatMuteRole{ AdminRole::None };
        PROPERTY( Required )
        AdminRole _suspendRole{ AdminRole::None };
        PROPERTY( Required )
        AdminRole _banRole{ AdminRole::None };
        PROPERTY( Required )
        AdminRole _matchBanRole{ AdminRole::None };
        /** @brief 채널 · 서버 범위 제재(입장 금지 · 채팅 금지)를 걸거나 풀 수 있는 가장 낮은 등급입니다(Support 이상). */
        PROPERTY( Required )
        AdminRole _scopedEntryBanRole{ AdminRole::None };
        PROPERTY( Required )
        AdminRole _scopedChatMuteRole{ AdminRole::None };
        /** @brief Operator 가 명령 하나로 자산 하나에 만들어 낼 수 있는 최대 양입니다(지급, GM 우편은 같은 자산의 첨부 합). 넘는 명령은 거절 감사 줄을 남긴다. */
        PROPERTY( Required, Min = 1, Max = 1000000000 )
        int64 _operatorMaxGrantAmount{ 0 };
        /** @brief Super 의 같은 상한입니다. Super 도 상한을 둬 오타 · 털린 계정 하나의 피해를 묶는다. */
        PROPERTY( Required, Min = 1, Max = 1000000000 )
        int64 _superMaxGrantAmount{ 0 };
        /** @brief Operator 가 명령 하나로 계정 하나에 발행할 수 있는 장비 개체 수입니다(지급 수량, GM 우편은 장비 첨부의 합). 원장 한 이동의 다리 수(16)를 넘지 못한다. */
        PROPERTY( Required, Min = 1, Max = 16 )
        int64 _operatorMaxEquipmentGrant{ 0 };
        /** @brief Super 의 같은 상한입니다. */
        PROPERTY( Required, Min = 1, Max = 16 )
        int64 _superMaxEquipmentGrant{ 0 };
        /** @brief 운영 롤백(원장 분개 거꾸로 적기)의 가장 낮은 등급입니다. Operator 아래면 기동이 실패합니다. */
        PROPERTY( Required )
        AdminRole _rollbackRole{ AdminRole::None };
        /** @brief 롤백 한 번이 고를 수 있는 가장 긴 기간(일)입니다. */
        PROPERTY( Required, Min = 1, Max = 3650 )
        int32 _rollbackMaxDays{ 0 };
        /** @brief 신고된 사용자 제작 콘텐츠를 내릴 수 있는 가장 낮은 등급입니다. Support 아래면 기동이 실패합니다. */
        PROPERTY( Required )
        AdminRole _contentTakeDownRole{ AdminRole::None };
    };
} // namespace sw
