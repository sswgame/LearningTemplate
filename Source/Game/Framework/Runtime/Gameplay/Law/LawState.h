/**
 * @file LawState.h
 * @brief 법 집행을 다룹니다. 범죄 목격(시야 콜백), 신고까지의 시간, 목격자 처치와 위협, 지역별 현상금과 수배 단계, 시간과 변장에 따른 감쇠, 현상금 지불, 보안관 추적 단계를 관리합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/RateAccumulator.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Character/AI/AIPerception.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct LawPursuitDef;

    class Archive;
    class LawCatalog;
    class NavGrid;
    class ValidationContext;
    class Wallet;

    /** @brief 범죄를 볼 수 있는 사람 하나입니다(게임이 범죄 때마다 근처 후보를 넘깁니다). */
    struct LawWitness
    {
        float3 _position{};
        float3 _forward{ 0.0f, 0.0f, 1.0f };
        uint64 _id{ 0 };
        uint8  _bLawman{ SW_FALSE }; ///< 보안관이다. 보면 그 자리에서 신고된 것과 같다
    };

    /**
     * @class ILawWitnessSight
     * @brief 목격자가 범죄 위치를 보았는지 게임이 답하는 인터페이스입니다(시야각, 가림, 밤, 안개).
     */
    class ILawWitnessSight
    {
    public:
        ILawWitnessSight()          = default;
        virtual ~ILawWitnessSight() = default;

        ILawWitnessSight( const ILawWitnessSight& )            = default;
        ILawWitnessSight& operator=( const ILawWitnessSight& ) = default;

        virtual bool canWitnessSee( const LawWitness& witness, const float3& crimePosition ) const = 0;
    };

    /**
     * @class LawPerceptionSight
     * @brief 기반 `AIPerception` 의 시야(거리, 시야각, 격자 가림)로 답하는 기본 시야입니다.
     */
    class SW_GAME_API LawPerceptionSight : public ILawWitnessSight
    {
    public:
        LawPerceptionSight( const AIPerceptionSettings& settings, const NavGrid* pGrid );

        bool canWitnessSee( const LawWitness& witness, const float3& crimePosition ) const override;

    private:
        AIPerception   _perception;
        const NavGrid* _pGrid;
    };

    /** @brief 현상금 지불 결과입니다. */
    ENUM()
    enum class LawPayResult : uint8
    {
        Ok = 0,
        UnknownRegion,
        NoBounty,
        ActivelyWanted, ///< 쫓기는 중에는 우체국에서 낼 수 없다
        NotEnoughMoney,
    };

    /** @brief `LawEvent` 의 종류입니다(`LawEvent::Type`). 사건별 소리 표(`EnumArray`)의 키라 리플렉션합니다. */
    ENUM()
    enum class LawEventType : uint8
    {
        Witnessed = 0,   ///< 누가 보았다(시민이며 신고를 기다린다)
        Unwitnessed,     ///< 아무도 못 보았다
        Reported,        ///< 신고됐다. 현상금과 수배가 오른다(_value 는 지금 현상금)
        ReportPrevented, ///< 목격자가 모두 처치되거나 위협당해서 신고되지 않는다
        WantedRaised,    ///< _value 는 수배 단계
        WantedLowered,   ///< 법을 따돌렸다(_value 는 수배 단계)
        BountyPaid,      ///< _value 는 낸 돈
        PursuitChanged,  ///< 추적 단계가 바뀌었다(_value 는 수배 단계)
        Count,
    };

    /** @brief 법 쪽에서 생긴 일입니다. */
    struct LawEvent
    {
        using Type = LawEventType; ///< 사건별 소리 표(`EnumArray`)의 키라 리플렉션하는 `LawEventType` 이다
        hashed_string _regionID{};
        hashed_string _crimeID{};
        uint64        _witnessID{ 0 };
        uint32        _incidentID{ 0 };
        int32         _value{ 0 };
        Type          _type{ Type::Witnessed };
    };

    /**
     * @class LawState
     * @brief 플레이어 한 명의 법적 처지입니다. 시간은 `update`(초)와 `advanceDay`(날)로만 흐릅니다(결정적).
     * @details 범죄 하나가 사건 하나다. 보안관이 보았으면 바로 신고하고, 시민이 보았으면 그 범죄의 신고 시간 뒤에 신고한다(목격자가 여럿이면
     *          가장 먼저 도착한 한 명이 신고하고 나머지는 지운다). 신고하기 전에 목격자를 처치하거나 위협하면(`silenceWitness`) 그 목격자의 신고는 지워지고,
     *          사건의 목격자가 모두 사라지면 그 범죄는 없던 일이 된다. 수배 단계는 법에 보이지 않는 동안(`setSeenByLaw( false )`) 지역의 식는 시간마다
     *          하나씩 내려가고, 변장하면 그만큼 빨리 식는다.
     */
    REFLECT( ReadValidate = validateRead, Abstract )
    class SW_GAME_API LawState
    {
    public:
        REFLECT_BODY();

        explicit LawState( const LawCatalog& catalog );

        /** @brief 읽은 칸이 빌린 카탈로그 · 서로와 맞는지 봅니다. 모르는 지역 · 범죄, 지역 수배 상한 위, 같은 지역의 두 기록, 다음 사건 번호 밖의 신고 대기를 거절합니다. */
        void validateRead( ValidationContext& context ) const;
        /** @brief 읽은 뒤 처리기(`SW_SERIALIZE_POST_READ`)입니다. 읽기 전의 알림을 비웁니다. */
        static void discardEventsAfterRead( void* pLaw );

        /**
         * @brief 범죄를 저지릅니다. 후보 중 @p sight 가 보았다고 한 사람만 목격자입니다.
         * @param pOutWitnessed 주면 누가 보았는지를 적습니다(시야 판정은 레이캐스트라 호출자가 다시 하지 않는다).
         * @return 사건 번호(1부터 시작)입니다. 범죄나 지역이 없거나 그 지역에서 죄가 아니면(`LawRegionDef::_listIgnoredCrime`) 0 입니다. 목격자가 없어도 번호는 붙습니다(평판은 게임이 바꿉니다).
         */
        uint32 commitCrime( const hashed_string& crimeID, const hashed_string& regionID, const float3& position, const vector<LawWitness>& listCandidate,
                            const ILawWitnessSight& sight, bool bMasked, bool* pOutWitnessed = nullptr );
        /**
         * @brief 목격 없이 법이 바로 아는 범죄입니다(탈옥). 그 자리에서 현상금과 수배가 오릅니다.
         * @return 사건 번호입니다. 범죄나 지역이 없거나 그 지역에서 죄가 아니면 0 입니다.
         */
        uint32 reportCrime( const hashed_string& crimeID, const hashed_string& regionID );
        /** @brief 목격자를 처치하거나 위협했음을 알립니다. 지운 신고 대기가 있으면 true 를 반환합니다(이미 신고했으면 늦은 것입니다). */
        bool silenceWitness( uint64 witnessID );
        /**
         * @brief 지금 수배를 쫓는 보안관이 @p position 의 플레이어를 보는지 판정해 `setSeenByLaw` 에 넣습니다.
         * @details @p position 에 가까운 보안관부터 추적 단계의 `_lawmen` 수만큼만 봅니다(수배가 없으면 아무도 찾지 않는다). 거리가 같으면 개체 번호가 작은 쪽이 먼저라 후보의 차례에 매이지 않습니다.
         */
        void updateSeenByLaw( const hashed_string& regionID, const float3& position, const vector<LawWitness>& listCandidate, const ILawWitnessSight& sight );
        /** @brief 옷을 갈아입었음을 알립니다(변장하면 수배가 빨리 식습니다). 새 범죄가 신고되면 변장이 풀립니다. */
        void setDisguised( bool bDisguised ) { _bDisguised = bDisguised ? SW_TRUE : SW_FALSE; }
        void update( GameSeconds frameTime );
        /** @brief 하루가 지났음을 알립니다. 현상금이 지역마다 줄어듭니다. */
        void advanceDay();
        /** @brief 현상금을 내고 그 지역의 기록을 지웁니다. 쫓기는 중에는 거절하지만 현상금 사냥꾼 단계(`LawPursuitDef::_bBountyHunter`)는 돈을 내면 수배도 풀립니다(숨어서는 식지 않는다). */
        LawPayResult payBounty( const hashed_string& regionID, Wallet& inoutWallet );
        /** @brief 형을 치르거나 보석금을 낸 것처럼 그 지역의 현상금 · 수배 · 신고 대기를 지웁니다(`CustodyState`). */
        void clearRecord( const hashed_string& regionID );

        int32 getBounty( const hashed_string& regionID ) const;
        int32 getWantedLevel( const hashed_string& regionID ) const;
        /** @brief 보낸 보안관이 지금 플레이어를 보고 있으면 true 입니다(`setSeenByLaw`). 기록이 없으면 false 입니다. */
        bool isSeenByLaw( const hashed_string& regionID ) const;
        /** @brief 지금 그 지역의 보안관 추적을 반환합니다(수배가 없으면 nullptr). */
        const LawPursuitDef* findPursuit( const hashed_string& regionID ) const;
        /** @brief 신고를 기다리는 목격자 수를 반환합니다. */
        int32 countPendingReports() const { return static_cast<int32>( _listPending.size() ); }
        void  pollEvents( vector<LawEvent>& outListEvent );
        /**
         * @brief 신고 대기의 목격자 오브젝트 id 를 아카이브의 표로 옮깁니다. `serializeState` 는 스스로 부릅니다.
         *        이 형식을 반사 칸으로 품은 쪽은 `StateIO::reflected` 가 `serializeState` 를 거치지 않으므로 그 뒤에 직접 부릅니다.
         */
        void remapObjectIDs( const StateIO& io );
        /**
         * @brief 지역 기록(현상금, 수배, 안 보인 시간, 법이 보는지), 신고 대기(남은 시간까지), 다음 사건 번호, 변장을 씁니다. 카탈로그는 싣지 않습니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 모르는 지역이나 범죄, 같은 지역의 두 기록, 다음 사건 번호 밖의 신고 대기이거나 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_STATE_IO();

        /** @brief 지역 하나의 현상금 · 수배 기록입니다(리플렉션 상태 칸의 원소 — 수배 상한은 카탈로그라 `LawState::validateRead` 가 본다). */
        REFLECT()
        struct RegionRecord
        {
            REFLECT_BODY();

            PROPERTY()
            hashed_string _regionID{};
            PROPERTY()
            RateAccumulator _unseenCycle{}; ///< 안 보인 시간을 지역의 수배 식는 시간(`_wantedCooldown`) 단위로 센 몫. 0 이상 1 미만 밖은 상태 코덱이 거절한다
            PROPERTY( Min = 0 )
            int32 _bounty{ 0 };
            PROPERTY( Min = 0 )
            int32 _wantedLevel{ 0 };
            PROPERTY( Min = 0, Max = 1 )
            uint8 _bSeenByLaw{ SW_FALSE };
        };

        /** @brief 신고를 기다리는 목격 하나입니다(리플렉션 상태 칸의 원소 — 범죄 · 지역이 카탈로그에 있는지와 사건 번호는 `LawState::validateRead` 가 본다). */
        REFLECT()
        struct PendingReport
        {
            REFLECT_BODY();

            PROPERTY()
            hashed_string _crimeID{};
            PROPERTY()
            hashed_string _regionID{};
            PROPERTY()
            uint64 _witnessID{ 0 };
            PROPERTY()
            uint32 _incidentID{ 0 };
            PROPERTY()
            Countdown _remaining{};
            PROPERTY( Min = 0, Max = 1 )
            uint8 _bMasked{ SW_FALSE };
        };

    private:
        RegionRecord*       findRecordMutable( const hashed_string& regionID );
        const RegionRecord* findRecord( const hashed_string& regionID ) const;
        RegionRecord&       getOrCreateRecord( const hashed_string& regionID );
        void                applyReport( const PendingReport& report );
        /** @brief 그 범죄가 그 지역에서 죄인지 봅니다(범죄 · 지역이 모두 있고 지역이 눈감지 않는다). */
        bool isPunishable( const hashed_string& crimeID, const hashed_string& regionID ) const;
        /** @brief 이 사건의 신고 대기를 모두 지웁니다(한 사람이 신고했다). */
        void discardIncident( uint32 incidentID );
        void setWantedLevel( RegionRecord& record, int32 wantedLevel );
        void pushEvent( LawEvent::Type type, const hashed_string& regionID, int32 value, uint32 incidentID = 0,
                        const hashed_string& crimeID = hashed_string{}, uint64 witnessID = 0 );

        /** @brief 법이 지금 플레이어를 보고 있는지 나타냅니다(보이는 동안 수배가 식지 않습니다). 모르는 지역이면 아무것도 하지 않습니다. */
        FUNCTION( TestCallable )
        void setSeenByLaw( const hashed_string& regionID, bool bSeen );

    private:
        PROPERTY( RuntimeState )
        vector<RegionRecord> _listRecord{};
        PROPERTY( RuntimeState )
        vector<PendingReport> _listPending{};
        PROPERTY( NoSave )
        NotificationBuffer<LawEvent> _eventBuffer;
        const LawCatalog*            _pCatalog;
        PROPERTY( RuntimeState )
        IDAllocator<uint32> _incidentIDAllocator{}; ///< 0 은 상태 코덱이 거절한다(`IDAllocator::serializeState`)
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bDisguised{ SW_FALSE };
    };
} // namespace sw
