/**
 * @file CustodyState.h
 * @brief 구금입니다. 체포(항복) → 압송 → 수감 → 형기 · 보석 · 탈옥, 소지품 압수와 회수, 기한 없이 가둔 NPC · 몬스터를 다룹니다.
 * @details 엘더스크롤 · 킹덤 컴 · GTA 의 감옥 자리다. 형기와 보석금은 지역 데이터(`LawRegionDef`)가, 날짜는 게임의 시계(`WorldClock`)가 정합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Inventory;
    class LawCatalog;
    class LawState;
    class ValidationContext;
    class Wallet;

    /** @brief 구금 단계입니다. */
    ENUM()
    enum class CustodyPhase : uint8
    {
        Free = 0,
        Arrested, ///< 붙잡혀 압송 중이다
        Jailed,   ///< 갇혀 형기를 치른다
    };

    /** @brief 보석 · 석방 결과입니다. */
    ENUM()
    enum class CustodyBailResult : uint8
    {
        Ok = 0,
        NotJailed,
        NoBail, ///< 기한 없이 가둔 상대는 보석이 없다
        NotEnoughMoney,
    };

    /** @brief 갇힌 쪽 하나의 기록입니다. */
    REFLECT()
    struct CustodyRecord
    {
        REFLECT_BODY();

        PROPERTY()
        uint64 _prisonerID{ 0 };
        PROPERTY()
        hashed_string _regionID{};
        PROPERTY( Min = 0 )
        int32 _sentenceDays{ 0 }; ///< 0 이면 기한이 없다(가둔 NPC · 몬스터)
        PROPERTY( Min = 0 )
        int32 _servedDays{ 0 };
        PROPERTY()
        CustodyPhase _stage{ CustodyPhase::Arrested };
    };

    /**
     * @class CustodyState
     * @brief 세계의 갇힌 쪽들입니다. 시간은 `serveDays` 로만 흐릅니다(결정적).
     */
    REFLECT( ReadValidate = validateRead, Abstract )
    class SW_GAME_API CustodyState
    {
    public:
        REFLECT_BODY();

        explicit CustodyState( const LawCatalog& catalog );

        /** @brief 읽은 기록이 모르는 지역을 가리키거나 한 상대의 기록이 둘이면 거절합니다. */
        void validateRead( ValidationContext& context ) const;

        /**
         * @brief 체포합니다(항복 포함). 그 지역의 현상금이 형기로 바뀌고 수배 기록은 지워집니다.
         * @return 형기(일)입니다. 현상금이 없거나 이미 갇혔거나 모르는 지역이면 0 입니다.
         */
        int32 arrest( uint64 prisonerID, const hashed_string& regionID, LawState& inoutLaw );
        /** @brief 죄 · 형기 없이 가둡니다(붙잡은 도적 · 몬스터 · 동료). 이미 갇혔거나 모르는 지역이면 false 입니다. */
        [[nodiscard]] bool capture( uint64 prisonerID, const hashed_string& regionID );
        /** @brief 압송을 마치고 가둡니다. 체포 상태가 아니면 false 입니다. */
        [[nodiscard]] bool imprison( uint64 prisonerID );
        /** @brief @p days 만큼 형기를 치릅니다. 다 치르면 기록이 지워집니다. 남은 날수를 반환합니다(갇히지 않았거나 기한이 없으면 0). */
        int32 serveDays( uint64 prisonerID, int32 days );
        /** @brief 남은 형기의 보석금을 내고 나옵니다. */
        CustodyBailResult payBail( uint64 prisonerID, Wallet& inoutWallet );
        /** @brief 탈옥합니다. 지역의 탈옥 범죄(`LawRegionDef::_escapeCrime`)가 @p inoutLaw 에 신고됩니다. 갇히거나 붙잡힌 상태가 아니면 false 입니다. */
        [[nodiscard]] bool escape( uint64 prisonerID, LawState& inoutLaw );
        /** @brief 풀어 줍니다. 기록이 없으면 false 입니다. */
        bool release( uint64 prisonerID );

        CustodyPhase findStage( uint64 prisonerID ) const;
        /** @brief 남은 형기(일)입니다. 기한이 없거나 갇히지 않았으면 0 입니다. */
        int32 getRemainingDays( uint64 prisonerID ) const;

        /** @brief 소지품을 모두 @p inoutTo 로 옮깁니다. 압수(가방 → 증거 상자)와 회수(상자 → 가방)가 같은 일입니다. 담을 자리가 없으면 넘침 목록에 둡니다. */
        static void transferBelongings( Inventory& inoutFrom, Inventory& inoutTo );

        SW_DECLARE_STATE_IO();

    private:
        friend struct CustodyStateTestAccess; ///< 테스트만 비공개 멤버를 본다

        CustodyRecord*       findRecordMutable( uint64 prisonerID );
        const CustodyRecord* findRecord( uint64 prisonerID ) const;
        /** @brief 남은 형기의 보석금입니다. 보석이 없으면 0 입니다. */
        int32 computeBail( uint64 prisonerID ) const;

    private:
        PROPERTY( RuntimeState )
        vector<CustodyRecord> _listRecord{};
        const LawCatalog*     _pCatalog;
    };
} // namespace sw
