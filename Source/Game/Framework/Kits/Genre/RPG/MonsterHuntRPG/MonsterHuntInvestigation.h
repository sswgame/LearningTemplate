/**
 * @file MonsterHuntInvestigation.h
 * @brief 계약을 다룹니다. 위쳐 감각으로 단서를 찾는 조사(조사 지점, 발견 순서, 단계의 단서를 모두 찾으면 다음 단계로 넘어가며 기반 `QuestLog` 에 진행을 알림)와 보상 흥정(분노 게이지가 있고 너무 올리면 결렬됨)을 관리합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct MonsterHuntClueDef;
    struct MonsterHuntContractDef;

    class Archive;
    class QuestLog;
    class MonsterHuntCatalog;

    /** @brief 조사 결과입니다. */
    ENUM()
    enum class MonsterHuntClueResult : uint8
    {
        Found = 0,
        UnknownClue, ///< 지금 단계의 단서가 아니다(다른 단계의 단서이거나 없는 단서)
        AlreadyFound,
        OutOfOrder, ///< 앞 순서의 단서를 먼저 찾아야 한다
        TooFar,
        Solved ///< 계약의 조사가 이미 끝났다
    };

    /** @brief `MonsterHuntInvestigationEvent` 의 종류입니다(`MonsterHuntInvestigationEvent::Kind`). 사건별 소리 표(`EnumArray`)의 키라 리플렉션합니다. */
    ENUM()
    enum class MonsterHuntInvestigationEventKind : uint8
    {
        ClueFound = 0,
        StepCompleted, ///< _stepID 단계가 끝나 다음 단계로 넘어간다
        Solved,        ///< 마지막 단계까지 끝났다
        Count
    };

    /** @brief 조사에서 생긴 일입니다. */
    struct MonsterHuntInvestigationEvent
    {
        using Kind = MonsterHuntInvestigationEventKind; ///< 사건별 소리 표(`EnumArray`)의 키라 리플렉션하는 `MonsterHuntInvestigationEventKind` 이다
        hashed_string _stepID{};
        hashed_string _clueID{};
        Kind          _kind{ Kind::ClueFound };
    };
} // namespace sw

namespace sw
{
    /**
     * @class MonsterHuntInvestigation
     * @brief 계약 하나의 조사입니다. 단서를 찾으면 일지에 `notify( "Clue", 단서 id )` 를 보내고, 단계를 끝내면 `notify( "Investigate", 단계 id )` 를 보냅니다.
     *        퀘스트 단계의 목표가 그 알림을 세게 하면 계약 퀘스트가 진행됩니다. 일지는 빌려 쓰며 조사보다 오래 살아야 합니다(계약 퀘스트가 없는 판은 진행 중인 퀘스트가 없는 일지를 줍니다).
     */
    REFLECT( Abstract )
    class SW_KIT_API MonsterHuntInvestigation
    {
    public:
        REFLECT_BODY();

        static constexpr const utf8* kClueNotifyKind = "Clue";
        static constexpr const utf8* kStepNotifyKind = "Investigate";

        /** @brief 계약으로 시작합니다. 맨 앞의 단서 없는 단계는 바로 넘깁니다(단계가 하나도 없으면 바로 끝납니다). 계약이 없으면 빈 값을 반환합니다. */
        [[nodiscard]] static optional<MonsterHuntInvestigation> make( const MonsterHuntCatalog& catalog, const hashed_string& contractID, QuestLog& questLog );
        /** @brief 위쳐 감각입니다. @p position 에서 @p senseRadius 안에 있는 단서 중 지금 찾을 수 있고(순서가 열려 있고) 아직 못 찾은 것을 반환합니다. */
        void senseClues( const float3& position, float32 senseRadius, vector<const MonsterHuntClueDef*>& outListClue ) const;
        /** @brief @p position 에서 단서를 조사합니다. */
        MonsterHuntClueResult investigate( const hashed_string& clueID, const float3& position );

        bool          isClueFound( const hashed_string& clueID ) const;
        bool          isSolved() const;
        int32         getStepIndex() const { return _stepIndex; }
        hashed_string getStepID() const;
        void          pollEvents( vector<MonsterHuntInvestigationEvent>& outListEvent );
        /**
         * @brief 계약 id, 단계, 지금 단계에서 찾은 단서를 씁니다. 빌려 온 퀘스트 일지와 카탈로그는 싣지 않습니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 계약이 카탈로그에 없거나 단계가 계약 밖이거나 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        MonsterHuntInvestigation( const MonsterHuntCatalog& catalog, const MonsterHuntContractDef& contract, QuestLog& questLog );

        /** @brief 지금 단계에서 아직 못 찾은 단서의 가장 작은 순서를 반환합니다. 다 찾았으면 없음입니다. */
        optional<int32> computeOpenOrder() const;
        bool            isFoundInternal( const hashed_string& clueID ) const;
        /** @brief 지금 단계의 단서를 다 찾았으면(단서가 없는 단계 포함) 일지에 알리고 찾을 것이 남은 단계까지 넘어갑니다. 끝까지 갔으면 끝남을 알립니다. */
        void advanceFinishedSteps();

    private:
        PROPERTY( RuntimeState )
        vector<hashed_string> _listFound{}; ///< 지금 단계에서 찾은 단서
        PROPERTY( Transient )
        NotificationBuffer<MonsterHuntInvestigationEvent> _eventBuffer;
        const MonsterHuntCatalog*                         _pCatalog; ///< 상태 바이트의 계약 id 로 찾는 카탈로그
        const MonsterHuntContractDef*                     _pContract;
        QuestLog*                                         _pQuestLog;
        PROPERTY( RuntimeState, Min = 0 )
        int32 _stepIndex{ 0 };
    };
} // namespace sw

namespace sw
{
    /** @brief 흥정 결과입니다. */
    ENUM()
    enum class MonsterHuntHaggleResult : uint8
    {
        Accepted = 0, ///< 받아들였다(흥정 끝)
        Countered,    ///< 새 제안을 냈다(`getOffer`)
        BrokenOff,    ///< 화가 나서 흥정을 끝냈다(처음 보상만 준다)
        Closed        ///< 이미 끝났다
    };

    /**
     * @class MonsterHuntHaggle
     * @brief 의뢰인과의 보상 흥정입니다(결정적). 요구가 지금 제안 이하이거나 의뢰인의 한도(처음 보상 × 한도 배율) 이하이면 받아들입니다. 넘으면
     *        분노가 (한 번마다 오르는 몫 + 한도를 넘긴 몫 / 처음 보상 × 분노 배율)만큼 오르고, 최대에 닿으면 결렬되어 처음 보상만 줍니다. 그 외에는 제안을 요구 쪽으로
     *        반만큼 올립니다(한도까지).
     */
    REFLECT( Abstract )
    class SW_KIT_API MonsterHuntHaggle
    {
    public:
        REFLECT_BODY();

        /** @brief 계약으로 흥정을 엽니다. 계약이 없으면 빈 값을 반환합니다. */
        [[nodiscard]] static optional<MonsterHuntHaggle> make( const MonsterHuntCatalog& catalog, const hashed_string& contractID );
        MonsterHuntHaggleResult                          propose( int32 askReward );
        /** @brief 지금 제안을 그대로 받습니다. */
        int32 acceptOffer();

        int32   getOffer() const { return _offer; }
        float32 getAnger() const { return _anger; }
        /** @brief 끝났으면 받을 보상을 반환합니다(끝나지 않았으면 0). */
        int32 getFinalReward() const { return _finalReward; }
        bool  isClosed() const { return _bClosed != SW_FALSE; }
        /**
         * @brief 계약 id, 화, 지금 제안, 받을 보상, 끝났는지를 씁니다. 카탈로그는 싣지 않습니다.
         *        `writeState` 가 쓴 바이트로 상태를 바꿉니다. 계약이 카탈로그에 없거나 바이트가 깨졌으면 상태를 바꾸지 않고 false 를 반환합니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        MonsterHuntHaggle( const MonsterHuntCatalog& catalog, const MonsterHuntContractDef& contract );

    private:
        const MonsterHuntCatalog*     _pCatalog; ///< 상태 바이트의 계약 id 로 찾는 카탈로그
        const MonsterHuntContractDef* _pContract;
        PROPERTY( RuntimeState, Min = 0 )
        float32 _anger{ 0.0f };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _offer{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _finalReward{ 0 };
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bClosed{ SW_FALSE };
    };
} // namespace sw
