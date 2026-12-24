/**
 * @file DialogueRecord.h
 * @brief 대화가 남기는 기록입니다: 지난 대화 · 본 노드 · 고른 선택 · 판정 결과 · 법정 기록(증거) · 잃은 신뢰.
 * @details 한 러너가 도는 동안 쌓이고 러너의 상태와 함께 저장됩니다. 선택 통계(`computeStats`)는 이 기록에서 세며 다른 플레이어 비율은 없습니다(서버가 있어야 한다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Game/Framework/Runtime/Gameplay/Deduction/ClueBoard.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 지난 대화 한 줄입니다. 글은 현지화 키이거나 원문이며 보일 때 풉니다. */
    REFLECT()
    struct SW_GAME_API DialogueRunnerLine
    {
        REFLECT_BODY();

        PROPERTY()
        string _speaker{};
        PROPERTY()
        string _text{};
        PROPERTY()
        uint32 _nodeID{ 0 };
    };

    /** @brief 선택 한 번입니다. `_choiceIndex` 가 -1 이면 제한 시간이 지나 말하지 않은 것입니다. */
    REFLECT()
    struct SW_GAME_API DialogueChoiceRecord
    {
        REFLECT_BODY();

        PROPERTY()
        uint32                 _nodeID{ 0 };
        static constexpr int32 kSilent = -1; ///< 말하지 않은 선택의 `_choiceIndex`

        PROPERTY()
        uint32 _speaker{ 0 };
        PROPERTY()
        int32 _choiceIndex{ 0 };
        PROPERTY()
        bool _bRemember{ false }; ///< 상대가 기억하는 선택("…는 기억할 것이다")
    };

    /** @brief 주사위 판정 한 번의 결과입니다. 노드마다 마지막 것만 남습니다. */
    REFLECT()
    struct SW_GAME_API DialogueCheckRecord
    {
        REFLECT_BODY();

        PROPERTY()
        uint32 _nodeID{ 0 };
        PROPERTY()
        int32 _roll{ 0 }; ///< 주사위 눈(유리 · 불리면 고른 눈)
        PROPERTY()
        int32 _modifier{ 0 };
        PROPERTY()
        bool _bSuccess{ false };
    };
} // namespace sw

namespace sw
{
    /** @brief 장 끝에 보이는 선택 통계입니다. */
    struct DialogueChapterStats
    {
        int32 _choiceCount{ 0 };
        int32 _silentCount{ 0 };
        int32 _rememberedCount{ 0 };
        int32 _passedCheckCount{ 0 };
        int32 _failedCheckCount{ 0 };
        int32 _pressCount{ 0 };
        int32 _wrongPresentCount{ 0 };
    };
} // namespace sw

namespace sw
{
    /** @brief 대화 기록 하나입니다. */
    REFLECT()
    class SW_GAME_API DialogueRecord
    {
    public:
        REFLECT_BODY();

        static constexpr size_t kMaxBacklogLines = 200; ///< 지난 대화에 남기는 줄 수(넘으면 오래된 것부터 버린다)

        void                              addLine( const string& speaker, const string& text, uint32 nodeID );
        const vector<DialogueRunnerLine>& getBacklog() const { return _listBacklog; }

        bool hasSeen( uint32 nodeID ) const;
        void markSeen( uint32 nodeID );

        void                                addChoice( const DialogueChoiceRecord& choice ) { _listChoice.push_back( choice ); }
        const vector<DialogueChoiceRecord>& getChoices() const { return _listChoice; }

        /** @brief 이 노드의 마지막 판정입니다. 없으면 비어 있습니다. */
        [[nodiscard]] optional<DialogueCheckRecord> findCheck( uint32 nodeID ) const;
        void                                        setCheck( const DialogueCheckRecord& check );
        const vector<DialogueCheckRecord>&          getChecks() const { return _listCheck; }

        void  addPress() { ++_pressCount; }
        void  addWrongPresent( int32 penalty );
        int32 getLostTrust() const { return _lostTrust; }
        void  resetLostTrust() { _lostTrust = 0; }
        void  restoreTrust( int32 amount ) { _lostTrust = amount < _lostTrust ? _lostTrust - amount : 0; }
        /** @brief 다른 증언과 맞대려고 붙잡은 증언 문장의 노드 id 입니다(0: 없음). */
        uint32 getMarkedStatement() const { return _markedStatement; }
        void   setMarkedStatement( uint32 nodeID ) { _markedStatement = nodeID; }

        ClueBoard&       getEvidence() { return _evidence; }
        const ClueBoard& getEvidence() const { return _evidence; }

        DialogueChapterStats computeStats() const;
        /** @brief 새 장: 모든 기록을 지웁니다. */
        void clear();
        /** @brief 읽은 상태가 규칙을 지키는지 봅니다. */
        [[nodiscard]] bool isConsistent() const;

    private:
        PROPERTY( RuntimeState )
        vector<DialogueRunnerLine> _listBacklog{};
        PROPERTY( RuntimeState )
        vector<uint32> _listSeenNode{}; ///< 넘기기(Skip)는 여기 있는 줄만 건너뛴다
        PROPERTY( RuntimeState )
        vector<DialogueChoiceRecord> _listChoice{};
        PROPERTY( RuntimeState )
        vector<DialogueCheckRecord> _listCheck{};
        PROPERTY( RuntimeState )
        ClueBoard _evidence{};
        PROPERTY( RuntimeState )
        int32 _lostTrust{ 0 };
        PROPERTY( RuntimeState )
        int32 _pressCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _wrongPresentCount{ 0 };
        PROPERTY( RuntimeState )
        uint32 _markedStatement{ 0 };
    };
} // namespace sw
