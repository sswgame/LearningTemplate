/**
 * @file QuestLog.h
 * @brief 퀘스트 일지입니다. 받기(선행 퀘스트, 레벨, 반복), 목표 진행 알림, 단계 넘기기, 선택지, 시간 제한, 완료와 실패와 포기, 보상 알림을 다룹니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Gameplay/Behavior/GameplayContext.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct QuestDef;
    struct QuestReward;
    struct QuestStep;
    struct TagID;

    class Archive;
    class QuestCatalog;
    class ValidationContext;

    /** @brief 퀘스트 상태입니다. */
    ENUM()
    enum class QuestStatus : uint8
    {
        NotStarted = 0,
        Active,
        Completed,
        Failed,
    };

    /** @brief 받기의 결과입니다. */
    ENUM()
    enum class QuestStartResult : uint8
    {
        Ok = 0,
        UnknownQuest,
        AlreadyActive,
        AlreadyDone, ///< 반복할 수 없는데 이미 끝냈다
        RequirementMissing,
        LevelTooLow,
        RetryPending,   ///< 실패했고 재도전 대기 시간이 남았다
        RetryForbidden, ///< 실패했고 재도전할 수 없는 퀘스트다
    };

    /** @brief 진행 중이거나 끝난 퀘스트 하나입니다. 리플렉션 구조체 — 일지의 상태 칸(`vector`)이 원소로 싣는다. */
    REFLECT()
    struct QuestProgress
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _questID{};
        PROPERTY()
        hashed_string _stageID{};
        PROPERTY()
        vector<int32> _listCount{}; ///< 지금 단계의 목표별 개수
        PROPERTY( Min = 0 )
        float32 _stageTime{ 0.0f };
        PROPERTY( Min = 0 )
        int32 _completedCount{ 0 };
        PROPERTY( Min = 0 )
        int32 _failedCount{ 0 }; ///< 규칙대로 실패한 횟수. 데이터가 바뀌어 읽기에서 실패로 둔 것은 세지 않는다(재도전 정책이 걸리지 않는다)
        PROPERTY( Min = 0 )
        float32 _retryWait{ 0.0f }; ///< 재도전까지 남은 초
        PROPERTY()
        hashed_string _checkpointStageID{}; ///< 마지막으로 들어선 `checkpoint` 단계
        PROPERTY()
        QuestStatus _status{ QuestStatus::NotStarted };
        PROPERTY( Min = 0, Max = 1 )
        uint8 _bAwaitingChoice{ SW_FALSE };
    };

    /** @brief 일지에서 일어난 일입니다. 보상은 정의 쪽을 가리키므로 카탈로그가 살아 있는 동안만 유효합니다. */
    struct QuestEvent
    {
        ENUM()
        enum class Type : uint8
        {
            Started = 0,
            ObjectiveProgress, ///< _objective 와 _value 가 지금 개수를 나타낸다
            ObjectiveDone,
            StageEntered, ///< 보상이 있으면 `_pReward` 에 담긴다
            AwaitingChoice,
            Completed,
            Failed,
            Abandoned,
        };
        hashed_string      _questID{};
        hashed_string      _stageID{};
        const QuestReward* _pReward{ nullptr };
        optional<int32>    _objective{}; ///< 목표 하나의 일(ObjectiveProgress · ObjectiveDone)에만 있다
        int32              _value{ 0 };
        Type               _type{ Type::Started };
    };

    /**
     * @class QuestLog
     * @brief 한 플레이어의 퀘스트입니다. 게임은 일어난 일을 `notify( "Kill", "wolf" )` 로 알리기만 하면 됩니다. 어느 퀘스트의 어느 목표가 그 일을 세는지는 일지가 판단합니다.
     * @details 단계에 들어서면 그 단계의 보상이 알림으로 나간다. 경험치와 아이템을 실제로 주는 것은 게임이다. 목표가 없고 다음 단계가 있는 단계는 바로 넘어간다(대사만 있는 단계).
     *          선택지가 있는 단계는 목표를 다 한 뒤 `choose` 를 기다린다. 카탈로그는 소유하지 않고 참조만 한다.
     */
    REFLECT( Abstract, ReadValidate = validateRead )
    class SW_GAME_API QuestLog
    {
    public:
        REFLECT_BODY();

        static constexpr int32           kMaxChainedStages = 32; ///< 한 번에 넘어가는 단계 수의 상한. 서로를 가리키는 단계에서 멈추게 한다
        static constexpr StateFormatDesc kStateFormat{ "QLOG" };

        /** @brief 카탈로그를 빌려 빈 일지를 엽니다. 카탈로그는 이 일지보다 오래 살아야 한다. 정의 없이 쓰는 판(허브)은 `QuestCatalog::getEmpty()` 를 주며, 빈 카탈로그의 일지는 읽은 진행을 정의 대조 없이 그대로 둔다. */
        explicit QuestLog( const QuestCatalog& catalog );
        /** @brief 보상 동작(`<Reward><Action>`)이 쓸 문맥입니다. 값을 복사합니다. 주지 않으면 세계 칸이 없어 동작이 실패합니다. */
        void setActionContext( const GameplayContext& context ) { _actionWorld = context; }
        /**
         * @brief 이 일지가 보상을 정하는 월드의 것인지입니다(`GameplayAuthority::Server`, 기본은 참). 거짓이면 동작의 실패를 경고하지 않습니다.
         * @details 넷 클라이언트의 일지도 같은 진행을 함께 센다. 서버만 하는 동작(`flag.set` · 저장 · 연출)은 거기서 실패를 돌려주는 것이 정해진 답이고, 데이터의 잘못은 서버의 일지가 알린다.
         */
        void setDecidesRewards( bool bDecides ) { _bDecidesRewards = bDecides ? SW_TRUE : SW_FALSE; }
        /** @brief 가방에 자리가 없어 아직 넣지 못한 지급 아이템입니다(상용 게임의 우편함). 일지와 함께 저장하고, `QuestLogComponent` 가 자리가 나면 넣습니다. */
        ItemStackList&       getHeldItems() { return _heldItems; }
        const ItemStackList& getHeldItems() const { return _heldItems; }

        QuestStartResult evaluateStart( const hashed_string& questID, int32 level ) const;
        QuestStartResult start( const hashed_string& questID, int32 level );
        /** @brief 일어난 일을 이름 대상으로 알립니다. 진행된 목표 수를 반환합니다. */
        int32 notify( const hashed_string& type, const hashed_string& target, int32 amount = 1 );
        /** @brief `notify` 를 퀘스트 @p questID 하나에만 알립니다. 건넨 물건처럼 한 번의 일이 한 퀘스트에만 세여야 할 때 씁니다. 진행된 목표 수를 반환합니다. */
        int32 notifyQuest( const hashed_string& questID, const hashed_string& type, const hashed_string& target, int32 amount = 1 );
        /** @brief 일어난 일을 태그 대상으로 알립니다(쓰러뜨린 대상의 태그 — `QuestObjective::_tag`). 진행된 목표 수를 반환합니다. */
        int32 notifyTag( const hashed_string& type, TagID tag, int32 amount = 1 );
        /** @brief 개수를 그대로 정합니다. 가진 아이템 수가 해당하며 버리면 줄어듭니다. 바뀐 목표 수를 반환합니다. */
        int32 notifyCount( const hashed_string& type, const hashed_string& target, int32 count );
        /** @brief 선택지를 고릅니다. 그 퀘스트가 선택을 기다리고 있지 않거나 없는 선택이면 false 입니다. */
        [[nodiscard]] bool choose( const hashed_string& questID, const hashed_string& choice );
        /** @brief 실패시킵니다. 호위 대상이 죽었을 때 등에 씁니다. */
        [[nodiscard]] bool fail( const hashed_string& questID );
        [[nodiscard]] bool abandon( const hashed_string& questID );
        /** @brief 시간 제한과 재도전 대기를 셉니다. `advanceTime` 뒤 제한을 넘긴 것이 있으면 `failExpired` 를 부르는 것과 같다. */
        void update( float32 deltaTime );
        /** @brief 시간만 셉니다(일지 자기 상태만 바꾼다). 단계 시간 제한을 넘긴 진행이 있으면 true 입니다 — `failExpired` 가 실패시킨다. */
        [[nodiscard]] bool advanceTime( float32 deltaTime );
        /** @brief 제한 시간을 넘긴 진행을 실패시킵니다. `<Failure>` 동작이 남의 오브젝트를 쓰므로 틱에서는 틱 뒤에 부른다. */
        void failExpired();

        QuestStatus          getStatus( const hashed_string& questID ) const;
        const QuestProgress* findProgress( const hashed_string& questID ) const;
        const QuestStep*     findCurrentStage( const hashed_string& questID ) const;
        /**
         * @brief 퀘스트 @p questID 의 지금 단계에 종류 @p type · 대상 @p target 의 목표가 아직 다 세지 않은 채 남아 있으면 true 입니다.
         * @details 퀘스트가 진행 중이고 선택을 기다리지 않을 때만이다. 월드 목표 마커(`QuestObjectiveMarkerComponent`)가 보일지 묻는다.
         */
        bool isObjectiveOpen( const hashed_string& questID, const hashed_string& type, const hashed_string& target ) const;
        /** @brief `isObjectiveOpen` 의 태그 대상 판입니다(`QuestObjective::_tag` — `Defeat`). */
        bool isTagObjectiveOpen( const hashed_string& questID, const hashed_string& type, TagID tag ) const;
        /** @brief 진행 중인 퀘스트의 id 목록입니다. 받은 순서입니다. */
        void collectActive( vector<hashed_string>& outListQuest ) const;
        /** @brief 쌓인 알림을 꺼내 돌려줍니다. 다음 `takeEvents` 까지 유효합니다(`EventBuffer::takeAll`). 받는 쪽 목록에 덧붙이지 않는다 — 비우기를 잊은 목록이 보상을 되풀이해 주었다. */
        [[nodiscard]] const vector<QuestEvent>& takeEvents() { return _eventBuffer.takeAll(); }
        /** @brief 퀘스트 정의 카탈로그입니다. */
        const QuestCatalog& getCatalog() const { return *_pCatalog; }
        /** @brief 같은 카탈로그의 일지 @p source 에서 @p questID 의 진행만 가져옵니다(협동 파티가 함께 하는 퀘스트). @p source 에 진행이 없으면 false 입니다. 알림은 없습니다. */
        [[nodiscard]] bool copyProgressFrom( const QuestLog& source, const hashed_string& questID )
        {
            const QuestProgress* const pSource = source.findProgress( questID );
            if ( pSource == nullptr )
                return false;
            QuestProgress* const pOwn = findProgressMutable( questID );
            if ( pOwn == nullptr )
                _listProgress.push_back( *pSource );
            else
                *pOwn = *pSource;
            return true;
        }
        /**
         * @brief 퀘스트마다 진행 상황(단계, 목표 개수, 단계 시간, 완료 횟수, 상태, 선택 대기)을 씁니다(리플렉션 상태 칸).
         *        `writeState` 가 쓴 바이트로 모두 복원합니다. 알림은 없습니다. 데이터가 깨졌으면 false 를 반환하고 상태는 바뀌지 않습니다.
         *        저장 뒤 데이터가 바뀌어도 일지는 열린다: 목표 수와 개수를 지금 단계에 맞추고, 지워진 단계의 진행 중 퀘스트는 실패로 둔다(다시 받을 수 있다).
         *        카탈로그(`initialize`)에 없는 퀘스트는 경고를 남기고 버린다. 데이터에서 지운 퀘스트 하나가 일지 전체를 막지 않게 하기 위해서이다.
         */
        SW_DECLARE_STATE_IO();
        /** @brief 읽기 검사입니다. id 가 빈 진행과 같은 퀘스트의 진행 둘을 거절한다(찾기는 앞의 것만 돌려주는데 알림은 둘 다 센다). 일지를 칸으로 든 형식의 상태 읽기도 이 검사를 탄다. */
        void validateRead( ValidationContext& context ) const;
        /** @brief 상태를 읽은 뒤 처리기(`SW_SERIALIZE_POST_READ`)가 부릅니다. 읽은 진행을 지금 카탈로그에 맞추고(없는 퀘스트는 버린다) 알림을 비운다. */
        void finishStateRead();

    private:
        QuestProgress* findProgressMutable( const hashed_string& questID );
        /** @brief 이미 찾은 진행 @p progress 의 지금 단계입니다. 진행 목록을 id 로 다시 찾지 않는다(`update` · `applyNotify` 가 진행마다 부른다). */
        const QuestStep* findStageOf( const QuestProgress& progress ) const;
        /** @brief 퀘스트 @p quest 를 단계 @p stageID 로 넘깁니다. 진행은 정의의 id 로 찾는다(보상 동작이 다른 퀘스트를 시작하면 진행 목록이 커져 진행과 그 안의 id 참조가 무효가 된다). */
        void enterStage( const QuestDef& quest, const hashed_string& stageID, int32 depth );
        /** @brief 진행 중인 @p questID 를 규칙대로 실패시키고 `<Failure>` 동작을 부릅니다(`fail` · 시간 초과 · 실패 단계 · 끊긴 데이터의 한 길). 동작이 진행 목록을 키울 수 있어 id 로 받는다. */
        void markFailed( const hashed_string& questID );
        /** @brief 단계 보상 · 실패의 동작을 부릅니다. */
        void invokeActions( const QuestReward& reward, const hashed_string& questID, const hashed_string& stageID );
        /** @brief 읽은 진행을 지금 데이터의 단계에 맞춥니다. 목표 표를 그 개수만큼 인덱스로 읽는 코드가 믿는 조건입니다. */
        static void reconcileWithDefinition( QuestProgress& inoutProgress, const QuestDef& quest );
        /** @brief 지금 단계의 필수 목표를 다 했으면 갈래 고르기를 기다리거나 다음 단계로 넘깁니다. @p depth 는 이어 넘어간 단계 수입니다(`kMaxChainedStages`). */
        void tryAdvance( QuestProgress& progress, int32 depth );
        /** @brief @p tag 가 유효하면 태그 대상 목표를, 아니면 이름 @p target 대상 목표를 셉니다. @p questID 가 비어 있으면 모든 퀘스트, 아니면 그 퀘스트만 봅니다. */
        int32 applyNotify( const hashed_string& questID, const hashed_string& type, const hashed_string& target, TagID tag, int32 value, bool bAbsolute );
        /** @brief 지금 단계에 @p matchObjective 가 고른 목표가 아직 다 세지 않은 채 남아 있으면 true 입니다(`isObjectiveOpen` · `isTagObjectiveOpen` 의 몸통). */
        template <typename TMatch>
        bool isObjectiveOpenWhere( const hashed_string& questID, const TMatch& matchObjective ) const;
        void pushEvent( QuestEvent::Type type, const QuestProgress& progress, optional<int32> objective = nullopt, int32 value = 0, const QuestReward* pReward = nullptr );

    private:
        PROPERTY( RuntimeState )
        vector<QuestProgress> _listProgress{};
        PROPERTY( RuntimeState )
        ItemStackList _heldItems{};
        PROPERTY( NoSave )
        NotificationBuffer<QuestEvent> _eventBuffer;
        const QuestCatalog*            _pCatalog; ///< 생성자가 받은 참조다(복사 · 이동 대입이 되도록 포인터로 든다). 널이 아니다
        PROPERTY( NoSave )
        GameplayContext _actionWorld;
        PROPERTY( NoSave )
        uint8 _bDecidesRewards;
    };
} // namespace sw
