/**
 * @file MinigameStack.h
 * @brief 미니게임 칸의 스택입니다 — 칸 하나는 켜진(또는 덮인) 미니게임과 그 미니게임을 덮기 전으로 돌아가는 길(돌아올 자리)입니다.
 * @details `MinigameSubsystem` 가 든다. 쌓기(`enter`: 미니게임 안에서 또 미니게임, 용과 같이의 가게 안 오락기)와 맨 위 교체(`switchTo`: 마리오 파티식 연속)를 같은 칸 모양으로 푼다.
 *          돌아올 자리는 들어간 방식마다 다른 값이라 한 형식(`std::variant`)으로 둔다 — 씬 전환은 찍은 씬, 하위 레벨은 얹은 씬 · 하위 레벨 이름, 첫 진입은 입구 씬.
 *          나중에 "세션 이동"(넷 세션의 서버 이동) 갈래를 더할 자리다. 덮인 미니게임의 정의는 그 아래 칸이 든다 — 돌아올 때 다시 켤 정의를 따로 적지 않는다.
 *          세이브(`writeSaveState`)는 칸마다 미니게임 이름과 돌아올 자리를 담는다 — 언리얼 Lyra 가 여행 URL 의 `?Experience=` 로 어느 경험인지 싣는 자리에, 덮인 바탕 씬까지 더한 것이다.
 *          엔진 서비스를 부르지 않는 값 형식이라 단위 테스트가 그대로 쓴다(`MinigameTest`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameDef.h"

#include <variant>

namespace sw
{
    class SaveBlockList;

    /**
     * @brief 씬 전환으로 들어간 칸의 돌아올 자리입니다 — 들어갈 때의 활성 씬과 찍은 봉투.
     * @details 봉투는 둘이다. 이 실행에서 들어간 칸은 `_snapshot` 으로 되살리고(모든 상태), 세이브 파일에는 세이브 목적의 `_saveSnapshot` 을 싣는다(스냅숏 목적은 같은 실행 안에서만 쓴다 —
     *          `SerializePurpose`). 세이브에서 되살린 칸은 `_saveSnapshot` 만 있다.
     */
    struct MinigameSuspendedScene
    {
        string        _scenePath;                ///< 다시 열 씬(에셋 id)
        vector<uint8> _snapshot;                 ///< 찍은 씬(`SerializePurpose::Snapshot`). 세이브에서 되살린 칸이면 비었다
        vector<uint8> _saveSnapshot;             ///< 찍은 씬(`SerializePurpose::SaveGame`). 저장을 막는 미니게임이면 비었다
        uint8         _bServerWorld{ SW_FALSE }; ///< 서버의 월드에서 찍었다(`SceneNetContextSubsystem::isServerWorld`) — 돌아온 씬도 서버의 것이다. 서버의 월드에서는 저장이 막혀 세이브에 실리지 않는다
    };

    /** @brief 하위 레벨로 들어간 칸의 돌아올 자리입니다 — 얹은 씬과 하위 레벨 이름(나올 때 뺀다). */
    struct MinigameSubLevelReturn
    {
        string        _scenePath;    ///< 하위 레벨을 얹은 바탕 씬(에셋 id) — 아직 활성일 때만 뺀다
        hashed_string _subLevelName; ///< 하위 레벨 이름(미니게임 이름)
    };

    /** @brief 돌아올 씬 없이 들어간 칸입니다(첫 진입이 미니게임, `gv_firstMinigame`). 나가면 gamesettings 입구 씬으로 간다. */
    struct MinigameEntranceReturn
    {
    };

    /** @brief 돌아올 자리입니다. 갈래를 더하면 나가기(`MinigameSubsystem::leave`)의 `std::visit` 이 빠진 갈래를 컴파일 오류로 알린다. 갈래 번호는 세이브 형식이다 — 새 갈래는 끝에 더한다. */
    using MinigameReturnPoint = std::variant<MinigameSuspendedScene, MinigameSubLevelReturn, MinigameEntranceReturn>;

    struct MinigameResultValue;

    /** @brief 스택 칸 하나입니다. */
    struct SW_GAME_API MinigameFrame
    {
        /** @brief 칸이 쥐는 저장 막기의 까닭입니다. */
        static constexpr const utf8* kSaveBlockReason = "minigame";

        MinigameDef         _definition;   ///< 이 칸의 미니게임
        MinigameReturnPoint _returnPoint;  ///< 이 미니게임을 덮기 전으로 돌아가는 길
        uint64              _matchID{ 0 }; ///< 매치형이면 배정받은 매치(`MinigameSubsystem::enterMatch`). 매치형이 아니면 0
        Subscription        _saveBlock{};  ///< 이 칸이 저장을 막는 동안 쥔다(`updateSaveBlock`) — 칸이 사라지면 풀린다

        /** @brief 저장할 수 없는 칸이면 @p saveBlockList 에 막기를 걸고, 할 수 있으면 풉니다. 쌓기(`MinigameStack::push`)는 스스로 부르고, 쌓인 칸의 정의 · 돌아올 자리를 바꾼 쪽이 부른다. */
        void updateSaveBlock( SaveBlockList& saveBlockList );
        /** @brief 매치 칸이면 정의의 점수 값(`_matchScore`)을 결과 값 목록에서 뺍니다 — 점수는 매치 서버가 순위표에 낸다(`MinigameSubsystem::findMatchScore`). 허브 보상 표로 가지 않게 한다. */
        void removeMatchScore( vector<MinigameResultValue>& inoutListValue ) const;

    private:
        /** @brief 이 칸 안에서 저장할 수 있으면 true 입니다 — 정의가 허락하고(`MinigameDef::_bSaveAllowed`), 덮은 씬이 있으면 그 세이브 봉투를 찍어 두었다. */
        bool canSave() const;
    };

    /** @brief 결과에 실려 바탕 판으로 넘어가는 값 하나입니다(번 돈 · 얻은 물건 수 · 점수). 이름의 뜻은 결과를 받는 쪽(허브 디렉터)이 정한다. */
    struct SW_GAME_API MinigameResultValue
    {
        /** @brief 번 돈(순이익)의 값 이름입니다 — 허브의 보상 표가 같은 이름을 적는다. */
        static constexpr const utf8* kMoneyName = "money";

        hashed_string _name; ///< 값 이름(예: 화폐 id · 아이템 id · `score`)
        int64         _amount{ 0 };
        hashed_string _claimKey{}; ///< 비면 이번 판의 값이고, 있으면 `_amount` 는 이 이름으로 지금까지 쌓인 합이다(`addCumulative`)

        /** @brief 번 돈 @p profit 이 있으면(0 보다 크면) 값 `kMoneyName` 으로 @p outListValue 에 더합니다 — 손해는 바탕 판으로 나가지 않는다. */
        static void addMoney( vector<MinigameResultValue>& outListValue, int64 profit )
        {
            if ( profit > 0 )
                outListValue.push_back( MinigameResultValue{ hashed_string( kMoneyName ), profit } );
        }
        /**
         * @brief 계정 진행(시즌 단계)에서 나온 보상의 합 @p total 을 @p claimKey 이름으로 @p outListValue 에 더합니다. 같은 이름 · 값의 줄은 하나로 모은다.
         * @details 진행은 플랫폼 통계에, 받은 보상은 허브 세이브에 있어 저장되는 때가 다르다. 이번에 는 양만 내면 그 사이에 끝난 실행의 보상이 사라지므로 늘 합을 내고, 받는 쪽이 준 양을 빼고 준다(`MinigameRewardComponent`).
         */
        static void addCumulative( vector<MinigameResultValue>& outListValue, const hashed_string& claimKey, const hashed_string& name, int64 total );
    };

    /**
     * @brief 미니게임이 끝나며 넘기는 결과입니다 — 돌아올 자리를 복원한 뒤에 넘긴다(복원이 파생 인스턴스 상태까지 되감으므로 번 것은 그 뒤에 얹는다).
     * @details 한 판 임시 상태(미니게임 지갑 · 창고 · 점수)는 디렉터가 소유하고 바탕 판(플레이어 진행 · 월드 상태)에 직접 쓰지 않는다 — 이 값 목록으로만 내보낸다
     *          (언리얼 매치 상태가 PlayerState 를 거치지 않고 끝에 정산하는 자리, `MatchGameModeComponent::finishMatch`).
     */
    struct MinigameResult
    {
        hashed_string               _minigame;   ///< 끝난 미니게임 이름
        hashed_string               _resultName; ///< 결과 이름(미니게임이 정한다 — 예: `win` · `lose`). 비었으면 결과 없이 나왔다
        vector<MinigameResultValue> _listValue;  ///< 바탕 판에 넘길 값(디렉터의 `collectMinigameResult`). 비었으면 넘길 것이 없다
    };

    /** @brief 세이브에 실린 칸 하나입니다(아래부터 위로) — 정의는 이름으로 다시 읽는다. */
    struct MinigameSavedFrame
    {
        hashed_string       _minigame;    ///< 미니게임 이름
        MinigameReturnPoint _returnPoint; ///< 돌아올 자리(찍은 씬은 `_saveSnapshot` 만 실린다)
    };

    /**
     * @class MinigameStack
     * @brief 미니게임 칸의 스택과 아직 넘기지 못한 결과입니다. 맨 위 칸만 켜져 있고, 아래 칸들은 덮여 꺼져 있다(`MinigameSubsystem`).
     * @details 결과는 받을 곳(나간 미니게임의 바탕 씬)이 설 때까지 여기 남아 한 번만 꺼내진다 — 돌아가던 로드가 밀려나도 · 칸을 비워도(`clear`) 남고, 스택을 통째로
     *          바꾸면(세이브의 미니게임) 함께 바뀐다. 진행이 갈리면(세이브를 되살림 · 게임이 끝남) 버린다 — 결과는 진행이라 세이브에 실려, 되살린 세이브의 것으로 바뀐다(`setResults`).
     */
    class SW_GAME_API MinigameStack
    {
    public:
        /** @brief 아직 넘기지 못한 결과 하나입니다. */
        struct PendingResult
        {
            string         _scenePath; ///< 받을 바탕 씬
            MinigameResult _result;
        };

        /** @brief 세이브에 실린 미니게임 상태입니다(`MinigameStack::writeSaveState`). 바이트 하나를 다 차지한다(읽기 끝에 남은 바이트가 없어야 한다). */
        struct SW_GAME_API SavedState
        {
            vector<MinigameSavedFrame> _listFrame;  ///< 아래부터 위로
            vector<PendingResult>      _listResult; ///< 넘기지 못한 결과(건 순서대로)

            /** @brief 칸마다 미니게임 이름 · 돌아올 자리 갈래 번호와 그 값, 결과마다 받을 씬 · 이름 · 값입니다. 씬은 GUID 참조로 놓고, 찍은 씬은 세이브 봉투만 싣는다. */
            SW_DECLARE_STATE_IO();
        };

        // 칸은 돌아올 씬의 소유를 들고 있어 복사할 수 없다 — 내보낸 클래스가 복사를 만들지 않게 막는다.
        MinigameStack()                                  = default;
        MinigameStack( const MinigameStack& )            = delete;
        MinigameStack& operator=( const MinigameStack& ) = delete;
        MinigameStack( MinigameStack&& )                 = default;
        MinigameStack& operator=( MinigameStack&& )      = default;

        /** @brief 칸이 없으면 true 입니다. */
        bool isEmpty() const { return _listFrame.empty(); }
        /** @brief 칸 수입니다(쌓인 깊이). */
        uint32 getDepth() const { return static_cast<uint32>( _listFrame.size() ); }
        /** @brief 칸을 하나 더 쌓아도 깊이 @p depthLimit 를 넘지 않으면 true 입니다. 한도가 0 이면(설정이 없다) false 입니다. */
        bool canPush( uint32 depthLimit ) const { return depthLimit > 0 && getDepth() < depthLimit; }

        /** @brief 칸을 맨 위에 쌓고 그 칸의 저장 막기를 @p saveBlockList 에 겁니다(`MinigameFrame::updateSaveBlock`). 한도는 부르는 쪽이 `canPush` 로 먼저 본다. */
        void push( MinigameFrame frame, SaveBlockList& saveBlockList );
        /** @brief 맨 위 칸을 꺼냅니다. 비었으면 false 이고 @p outFrame 은 그대로입니다. */
        [[nodiscard]] bool pop( MinigameFrame& outFrame );
        /** @brief 칸마다 미니게임 이름 · 돌아올 자리와, 넘기지 못한 결과를 씁니다. 둘 다 없으면 빈 바이트이고 true 입니다. 쓰기가 한도를 넘으면 빈 바이트와 false 입니다(칸이 있는 스택을 빈 스택으로 싣지 않는다). */
        [[nodiscard]] bool writeSaveState( vector<uint8>& outBytes ) const;
        /** @brief `writeSaveState` 의 짝입니다. 빈 바이트면 빈 상태이고, 깨졌으면 오류를 남기고 false 입니다(@p outState 는 그대로). */
        [[nodiscard]] static bool readSaveState( const vector<uint8>& bytes, SavedState& outState );
        /** @brief 칸의 미니게임 이름 · 돌아올 자리 갈래가 @p listFrame 과 순서까지 같으면 true 입니다(세이브를 이 자리에서 되살릴 수 있다). */
        bool matches( const vector<MinigameSavedFrame>& listFrame ) const;
        /** @brief 칸의 돌아올 자리를 @p listFrame 의 것으로 바꿉니다(같은 미니게임 안에서 세이브를 되살린 뒤 — `matches` 인 목록만 받는다). */
        void applyReturnPoints( vector<MinigameSavedFrame> listFrame, SaveBlockList& saveBlockList );
        /** @brief 칸을 모두 버립니다(저장 막기도 풀린다). 넘기지 못한 결과는 남습니다. */
        void clear() { _listFrame.clear(); }
        /** @brief 바탕 씬 @p scenePath 에서 받을 결과를 남깁니다. */
        void pushResult( const string& scenePath, MinigameResult result );
        /** @brief 바탕 씬 @p scenePath 에서 받을 결과를 건 순서대로 꺼냅니다(꺼낸 것은 남지 않는다). 없으면 빈 목록입니다. */
        [[nodiscard]] vector<MinigameResult> takeResults( const string& scenePath );
        /** @brief 넘기지 못한 결과를 모두 버립니다 — 그 결과를 번 진행이 끝났다. */
        void clearResults() { _listResult.clear(); }
        /** @brief 넘기지 못한 결과를 @p listResult 로 바꿉니다(되살린 세이브의 것). */
        void setResults( vector<PendingResult> listResult ) { _listResult = std::move( listResult ); }
        /** @brief 넘기지 못한 결과 수입니다. */
        size_t getResultCount() const { return _listResult.size(); }

        /** @brief 칸 목록입니다(아래부터 위로). */
        const vector<MinigameFrame>& getFrames() const { return _listFrame; }
        /** @brief 맨 위 칸입니다. 비었으면 nullptr 입니다. */
        MinigameFrame*       findTop() { return _listFrame.empty() ? nullptr : &_listFrame.back(); }
        const MinigameFrame* findTop() const { return _listFrame.empty() ? nullptr : &_listFrame.back(); }
        /** @brief 맨 위 칸 바로 아래 칸(맨 위가 덮은 미니게임)입니다. 없으면 nullptr 입니다. */
        const MinigameFrame* findCovered() const { return _listFrame.size() < 2 ? nullptr : &_listFrame[_listFrame.size() - 2]; }
        /** @brief 쌓인 매치 칸의 매치입니다(매치는 한 번에 하나). 없으면 0 입니다. */
        uint64 findMatchID() const;

    private:
        vector<MinigameFrame> _listFrame;  ///< 아래부터 위로
        vector<PendingResult> _listResult; ///< 건 순서대로
    };
} // namespace sw
