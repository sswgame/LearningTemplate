#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/DelegateSlot.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Time/Countdown.h"

#include "Engine/Audio/Interface/ISoundPlayer.h"
#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Gameplay/Behavior/ConditionExpr.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/Gameplay/Dialogue/DialogueGraphAsset.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/DeferredStateRestore.h"

#include "Game/Framework/Runtime/Gameplay/Dialogue/DialogueRecord.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct DialogueStepInput;

    class FacialAnimationComponent;
    class GameFlags;
    class GameObject;
    class ISubtitleSink;

    ENUM()
    enum class DialogueRunnerState : uint8
    {
        Idle,
        ShowingDialogue,
        WaitingForChoice,
        Finished,
    };

    /** @brief 대사를 넘기는 방식입니다. 선택지에서는 어느 방식이든 사람을 기다립니다. */
    ENUM()
    enum class DialoguePlaybackMode : uint8
    {
        Manual = 0,
        Auto, /**< 글이 다 나오고 `_autoDelay` 뒤 넘긴다 */
        Skip, /**< 본 적 있는 줄을 빨리 넘기고, 처음 보는 줄에서 `Manual` 로 돌아간다 */
    };

    /**
     * @brief 러너의 화자 표 한 줄 — 그래프의 화자 id 에 묶인 이 씬의 오브젝트입니다(시퀀서 `SequenceBindingSlot` 과 같은 모양).
     * @details 오브젝트는 핸들 PROPERTY 라 씬 파일에는 엔티티의 파일 id 로 적힌다 — 이름을 바꿔도 끊기지 않는다. 이름으로 찾는 폴백은 없다.
     */
    REFLECT()
    struct SW_GAME_API DialogueSpeakerContextKey
    {
        REFLECT_BODY();

        PROPERTY( Min = 1, Tooltip = "Speaker id in the dialogue graph" )
        uint32 _speaker{ kDialogueNoSpeaker };
        PROPERTY( Tooltip = "Scene object that speaks as that speaker" )
        GameObjectHandle _object{};
    };

    /** @brief 그래프를 받을 때 Branch · Action 노드를 컴파일해 둔 것입니다. 대화 중에 글을 읽지 않습니다. */
    struct DialogueCompiledNode
    {
        ConditionExpr  _condition{};
        GameActionCall _action{};
        uint32         _nodeID{ 0 };
    };

    SW_DECLARE_DELEGATE( void, OnDialogueLineDelegate, const string& speaker, const string& text );
    SW_DECLARE_DELEGATE( void, OnDialogueChoicesDelegate, const vector<string>& listChoice );
    SW_DECLARE_DELEGATE( void, OnDialogueEventDelegate, const string& command );
    using DialogueFinishedDelegate = Delegate<void()>;

    REFLECT()
    class SW_GAME_API DialogueRunnerComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( DialogueRunnerComponent );
        /** @brief 대화 진행(상태 · 노드 · 진행 번호)을 코덱 상태 바이트로만 싣습니다(`io.reflected`). */
        static constexpr bool kStateBytesRoot = true;

        PROPERTY( Category = "Dialogue", DisplayName = "Graph", Tooltip = "Dialogue graph asset" )
        AssetRef<DialogueGraphAsset> _graphPath;
        PROPERTY( Category = "Dialogue", DisplayName = "Post Subtitles", Tooltip = "Also show each line as a subtitle (leave off when a dialogue UI already shows the text)" )
        uint8 _bPostSubtitles : 1;
        /** @brief 그래프의 화자 id 마다 이 씬의 오브젝트입니다. 같은 그래프를 다른 씬 · 다른 캐릭터에 다시 쓴다. */
        PROPERTY( Category = "Dialogue", DisplayName = "Speakers", Tooltip = "Scene object for each speaker id of the graph" )
        vector<DialogueSpeakerContextKey> _listSpeakerSlot{};

        /** @brief 혼자 하는 판의 주사위 판정 씨앗입니다. 서버 월드는 운영체제 난수를 씁니다(`WorldSeed`). */
        PROPERTY( Category = "Dialogue", DisplayName = "Check Seed", Tooltip = "Seed of the dice checks in a standalone game" )
        uint32 _checkSeed{ 1 };
        PROPERTY( Category = "Dialogue", DisplayName = "Auto Delay", Units = s, Min = 0.1, Tooltip = "Auto mode: pause after a line has been typed" )
        Duration _autoDelay{ Duration::fromSeconds( 1.5 ) };

        static constexpr int32 kMaxChainedNodes = 64; ///< 사람을 기다리지 않고 한 번에 지나가는 노드 수의 상한

        explicit DialogueRunnerComponent( GameObject& owner );
        ~DialogueRunnerComponent() override = default;

        void onBeginPlay() override;
        void onEndPlay() override;
        /** @brief 읽어 들인 `_graphPath` 로 그래프를 다시 엽니다. 플레이 전(에디터)에도 Start Dialogue 가 그 그래프를 돌립니다. */
        void onPostLoad() override;
        /** @brief `_graphPath` 가 바뀌면 그 그래프를 다시 엽니다. */
        void onPropertyChanged( PropertyName propertyName ) override;
        /** @brief 대화의 진행(상태 · 지금 노드 · 진행 번호)입니다. 줄 · 선택지는 노드에서 다시 선다. 그래프를 연 뒤(`onBeginPlay`)에 되돌린다. */
        SW_DECLARE_STATE_IO_OR_REVERT();
        SW_DEFERRED_STATE_RESTORE( _restore );

        [[nodiscard]] bool loadGraphFile( const AssetID& assetID );
        /** @brief 이미 만든 그래프를 씁니다. 코드로 만든 그래프나 에디터에서 넘긴 그래프를 받으며, 진행 중인 대화는 멈추지 않습니다. 틀린 조건 · 동작이 있으면 오류를 남기고 빈 그래프가 됩니다. */
        void setGraph( DialogueGraphAsset graph );

        void onTick( TickContext& context ) override;
        /**
         * @brief 타자 출력 · 선택 제한 시간 · 자동/빨리 넘기기를 @p deltaTime 만큼 진행합니다. `onTick` 이 틱 뒤에 부릅니다(알림 · 소리 · 동작은 게임 스레드에서만).
         */
        void update( GameSeconds deltaTime );

        FUNCTION( Category = "Playback", DisplayName = "Start Dialogue", CallInEditor, DevCommand = "dialogue.start", Tooltip = "Start the dialogue at this node (0: the Start node)" )
        bool startDialogue( uint32 startNodeID = 0 );
        /** @brief @p listener 를 듣는 쪽으로 대화를 엽니다(상호작용 · `dialogue.start` 동작). 이미 말하는 중이면 끊지 않고 false 입니다. */
        [[nodiscard]] bool startDialogueWith( const GameObjectHandle& listener, uint32 startNodeID = 0 );
        FUNCTION( DevCommand = "dialogue.advance", Tooltip = "Go to the next line" )
        bool advance();
        /** @brief 글이 나오는 중이면 한 번에 다 보이고, 다 보였으면 넘깁니다(플레이어의 진행 입력). */
        FUNCTION( DevCommand = "dialogue.confirm", Tooltip = "Player confirm: finish typing, or advance" )
        bool confirm();
        /** @brief 선택지 @p choiceIndex 를 고릅니다(선택 화면 · 사건 화면). 선택을 기다리는 때가 아니거나 없는 번호면 false 입니다. */
        bool selectChoice( int32 choiceIndex );
        /** @brief 증언 문장을 추궁합니다. 추궁 핀이 없으면 false 입니다. */
        FUNCTION( DevCommand = "dialogue.press", Tooltip = "Press the current testimony statement" )
        bool press();
        /** @brief 증언 문장에 법정 기록의 증거를 내밉니다. 맞으면 true, 틀리면 신뢰를 잃고 false, 가지지 않은 증거는 벌 없이 false 입니다. */
        FUNCTION( DevCommand = "dialogue.present", Tooltip = "Present a court record entry against the current statement" )
        bool present( string_view evidenceID );
        /** @brief 증언의 앞 문장으로 돌아갑니다. */
        FUNCTION( DevCommand = "dialogue.rewind", Tooltip = "Go back to the previous testimony statement" )
        bool rewind();
        /** @brief 지금 증언 문장을 다른 배심원의 문장과 맞대려고 붙잡습니다. */
        FUNCTION( DevCommand = "dialogue.mark", Tooltip = "Hold the current testimony statement for a comparison" )
        bool mark();
        /**
         * @brief 붙잡은 문장과 지금 문장을 맞댑니다. 어느 한쪽의 `_conflictNode` 가 다른 쪽이면 그 노드의 제시 핀으로 가고 true 입니다.
         * @details 어긋나지 않는 짝은 신뢰를 잃고 false, 붙잡은 것이 없거나 같은 문장이면 벌 없이 false 입니다.
         */
        FUNCTION( DevCommand = "dialogue.contrast", Tooltip = "Compare the held statement with the current one" )
        bool presentContradiction();
        /** @brief 그래프의 증거 @p evidenceID 를 법정 기록에 더합니다(조사 · 감식). 그래프에 없거나 설명 개정이 없으면 false 입니다. */
        [[nodiscard]] bool grantRecordItem( const hashed_string& evidenceID, int32 revision );

        /** @brief 버릇이 있는 증언에서 집중을 켜고 끕니다(글이 느리게 되풀이된다). 버릇이 없으면 false 입니다. */
        FUNCTION( DevCommand = "dialogue.perceive", Tooltip = "Watch the current statement slowly for a tic" )
        bool perceive();
        /** @brief 집중 중에 버릇 구간에서 부르면 제시 핀으로 갑니다. 구간 밖이면 신뢰를 잃습니다. */
        FUNCTION( DevCommand = "dialogue.catch", Tooltip = "Call out the tic while it is on screen" )
        bool catchTic();
        /** @brief 집중 중이고 글이 버릇 구간을 지나는 중인지입니다. 화면은 이때 증인을 움찔거리게 합니다. */
        FUNCTION( Watch = "Dialogue.TicShowing", Tooltip = "1 while the tic of the watched statement is on screen" )
        bool isTicShowing() const;
        FUNCTION( Watch = "Dialogue.Perceiving", Tooltip = "1 while watching a statement for a tic" )
        bool isPerceiving() const { return _bPerceiving; }
        FUNCTION( Watch = "Dialogue.Shouting", Tooltip = "1 while the interjection is on screen" )
        bool isShouting() const { return _shoutTimer.isActive(); }
        /** @brief 지금 외침 글입니다(현지화 키이거나 원문). 외침이 없으면 비어 있습니다. */
        const string& getShoutText() const;
        FUNCTION( Watch = "Dialogue.Locks", Tooltip = "Mind locks still closed at the current line" )
        int32 countLocks() const;

        /** @brief 법정 기록의 증거를 3D 로 살피기 시작합니다(방향은 처음으로). 가지지 않았으면 false 입니다. */
        FUNCTION( DevCommand = "dialogue.inspect", Tooltip = "Examine a court record entry in 3D" )
        bool inspect( string_view evidenceID );
        /** @brief 살피는 증거를 돌립니다(도). */
        FUNCTION( DevCommand = "dialogue.rotate", Tooltip = "Rotate the examined entry by yaw and pitch degrees" )
        bool rotateEvidence( float32 yawDelta, float32 pitchDelta );
        /** @brief 살피는 면의 숨은 부분을 확인합니다. 방향이 맞으면 설명이 갱신되고 true 입니다. */
        FUNCTION( DevCommand = "dialogue.examine", Tooltip = "Check the side of the examined entry that faces you" )
        bool examineRecordItem();
        /** @brief 3D 살피기를 닫습니다. */
        void closeInspect() { _inspected = hashed_string{}; }
        /** @brief 살피는 증거 id 입니다. 없으면 비어 있습니다. */
        const hashed_string& getInspected() const { return _inspected; }
        FUNCTION( Watch = "Dialogue.InspectYaw", Tooltip = "Yaw of the examined entry" )
        float32 getInspectYaw() const { return _inspectYaw; }
        FUNCTION( Watch = "Dialogue.InspectPitch", Tooltip = "Pitch of the examined entry" )
        float32                   getInspectPitch() const { return _inspectPitch; }
        const DialogueGraphAsset& getGraph() const { return _graph; }

        /** @brief 넘기기 방식을 `Manual` · `Auto` · `Skip` 이름으로 정합니다. 모르는 이름은 false 입니다. */
        FUNCTION( DevCommand = "dialogue.mode", Tooltip = "Playback mode: Manual, Auto or Skip" )
        bool                 setPlaybackMode( string_view modeName );
        DialoguePlaybackMode getPlaybackMode() const { return _mode; }
        void                 stopDialogue();
        /** @brief 새 장: 지난 대화 · 선택 · 판정 · 법정 기록을 지웁니다. */
        void clearRecord() { _record.clear(); }

        const DialogueRecord& getRecord() const { return _record; }
        /**
         * @brief 지금 글 가운데 타자 출력이 보인 만큼입니다(현지화를 푼 글).
         * @details HUD 가 프레임마다 부른다. 글 · 보인 글자 수 · 텍스트 버전(언어 · 표)이 바뀐 때만 다시 풀고, 다 나온 줄은 언어가 바뀌어도 통째로 보인다.
         */
        const string& getRevealedText() const;
        FUNCTION( Watch = "Dialogue.Revealing", Tooltip = "1 while the line is still being typed" )
        bool isRevealing() const { return _revealProgress < static_cast<float32>( _revealTotal ); }
        /** @brief 지금 줄의 화자 자세(초상화) 이름입니다. */
        const hashed_string& getCurrentPose() const { return _currentPose; }
        FUNCTION( Watch = "Dialogue.Trust", Tooltip = "Trust left in the cross-examination" )
        int32 getTrust() const;
        FUNCTION( Watch = "Dialogue.Marked", Tooltip = "Node id of the held testimony statement (0: none)" )
        uint32 getMarkedStatement() const { return _record.getMarkedStatement(); }
        FUNCTION( Watch = "Dialogue.ChoiceRemaining", Tooltip = "Seconds left to answer the choice" )
        float32 getChoiceRemaining() const { return _choiceTimer.getRemaining(); }
        FUNCTION( Watch = "Dialogue.Backlog", Tooltip = "Number of lines in the dialogue log" )
        uint32 countBacklog() const { return static_cast<uint32>( _record.getBacklog().size() ); }
        FUNCTION( Watch = "Dialogue.Checks", Tooltip = "Number of dice checks made" )
        uint32 countChecks() const { return static_cast<uint32>( _record.getChecks().size() ); }
        FUNCTION( Watch = "Dialogue.Choices", Tooltip = "Number of choices made" )
        int32 countChoices() const { return _record.computeStats()._choiceCount; }
        FUNCTION( Watch = "Dialogue.Remembered", Tooltip = "Number of choices the speaker remembers" )
        int32 countRemembered() const { return _record.computeStats()._rememberedCount; }
        FUNCTION( Watch = "Dialogue.Silent", Tooltip = "Number of choices left unanswered" )
        int32 countSilent() const { return _record.computeStats()._silentCount; }
        /** @brief 법정 기록에 든 증거의 설명 개정 번호입니다. 없으면 비어 있습니다. */
        FUNCTION( Watch = "Dialogue.Evidence", Tooltip = "Description revision of the court record entry given as key" )
        optional<int32> findEvidenceRevision( const hashed_string& evidenceID ) const { return _record.getEvidence().findRevision( evidenceID ); }
        /**
         * @brief 에디터 대사 미리보기입니다. 이 러너의 그래프가 @p graphPath 면 줄을 보이고 화자 @p speakerID 에 묶인 오브젝트를 돌려줍니다(에디터가 그것을 고른다).
         * @details 다른 그래프의 러너는 아무것도 하지 않고 무효 핸들을 돌려준다. 화자 이름은 이 러너의 그래프 화자 목록에서 푼다 — 씬 오브젝트를 이름으로 찾지 않는다.
         */
        FUNCTION( Category = "Preview", DisplayName = "Preview Line", EditorPreview = "DialogueLine" )
        GameObjectHandle previewLine( string graphPath, uint32 speakerID, string text );
        /** @brief 화자 @p speakerID 에 묶인 살아 있는 오브젝트입니다. 묶이지 않았으면 nullptr 입니다. */
        GameObject* findSpeakerObject( uint32 speakerID ) const;
        /** @brief 화자 @p speakerID 를 @p object 에 묶습니다(칸이 있으면 바꾸고, 무효 핸들이면 칸을 지운다). 코드 · 테스트가 쓴다 — 씬 파일은 PROPERTY 로 든다. */
        void setSpeakerObject( uint32 speakerID, GameObjectHandle object );

        /** @brief Branch 조건 · 판정 · `flag.*` 동작이 읽고 쓰는 플래그를 따로 줄 때 씁니다(빌려 쓰므로 러너보다 오래 살아야 한다). nullptr 이면 씬의 열린 월드 플래그(`IGameFlagsOwner`)입니다. */
        void setFlags( GameFlags* pFlags );
        /** @brief 조건 · 동작이 쓸 문맥의 바탕입니다(태그 · 달력 칸 등). 값을 복사합니다. 플래그는 `setFlags` 가 얹습니다. */
        void setGameplayContext( const GameplayContext& context );
        /** @brief 말을 거는 플레이어입니다. 조건 · 동작(`reputationTier` · `reputation.act` · `questDone`)이 그 오브젝트의 평판 · 일지를 읽고 씁니다. 저장하지 않으니 대화를 잇는 쪽이 다시 정합니다. */
        void setListener( GameObjectHandle listener ) { _listener = listener; }
        /** @brief `_bPostSubtitles` 가 줄을 보낼 곳입니다. 테스트가 정하며 nullptr 이면 엔진 서비스(`ISubtitleSink`, 전용 서버는 없다)를 씁니다. 빌려 씁니다. */
        void setSubtitleSink( ISubtitleSink* pSubtitleSink ) { _pSubtitleSinkOverride = pSubtitleSink; }

        FUNCTION( Watch = "Dialogue.State", Tooltip = "Runner state" )
        DialogueRunnerState getState() const;
        FUNCTION( Watch = "Dialogue.Node", Tooltip = "Id of the current node" )
        uint32 getCurrentNodeID() const;
        /** @brief 지금 줄의 화자 이름 · 글 · 선택지입니다. 현지화 키이거나 원문이며 보이는 쪽(글 위젯 · 자막)이 그릴 때 풉니다 — 푼 글을 들면 대화 중에 언어를 바꿔도 그대로다. */
        const string& getCurrentSpeaker() const;
        /** @brief 지금 줄의 화자 id 입니다(없으면 `kDialogueNoSpeaker`). `findSpeakerObject` 로 오브젝트를 얻는다. */
        uint32                getCurrentSpeakerID() const { return _currentSpeakerID; }
        const string&         getCurrentText() const;
        const vector<string>& getCurrentChoices() const;

        // 대화 알림 칸은 칸마다 주인이 하나다(대화 UI) — 거는 쪽이 구독을 쥐고, 놓으면 칸이 빈다(이미 차 있으면 단언, `DelegateSlot`).
        [[nodiscard]] Subscription registerDialogueLine( OnDialogueLineDelegate func ) { return _onLine.bind( std::move( func ) ); }
        [[nodiscard]] Subscription registerDialogueChoices( OnDialogueChoicesDelegate func ) { return _onChoices.bind( std::move( func ) ); }
        /** @brief 선택지를 받는 화면이 걸려 있는지입니다. 없으면 선택에서 멈춘 대화를 이을 길이 없다. */
        bool hasChoiceView() const { return _onChoices.isBound(); }
        /** @brief 대화가 열려 있는지입니다(줄을 보이는 중이거나 선택을 기다리는 중). */
        bool                       isWaiting() const { return _state == DialogueRunnerState::ShowingDialogue || _state == DialogueRunnerState::WaitingForChoice; }
        [[nodiscard]] Subscription registerDialogueEvent( OnDialogueEventDelegate func ) { return _onEvent.bind( std::move( func ) ); }
        [[nodiscard]] Subscription registerDialogueFinished( DialogueFinishedDelegate func ) { return _onFinished.bind( std::move( func ) ); }

    private:
        /** @brief `_graph` 의 Branch · Action 노드를 컴파일합니다. 틀린 글이 하나라도 있으면(오류는 로그에 남는다) 그래프를 비우고 false 입니다. 대화가 틀린 분기를 타지 않게 로드에서 멈춘다. */
        [[nodiscard]] bool compileGraph();
        /** @brief 같은 오브젝트의 상호작용이 끝났을 때 @p user 를 듣는 이로 두고 대화를 처음부터 엽니다. 이미 사람을 기다리는 중이면 그대로 둡니다. */
        void handleUsed( const GameObject& user );
        /** @brief 쓸 플래그입니다(`setFlags` 로 준 것,없으면 씬의 월드 플래그). 둘 다 없으면 nullptr 입니다. */
        GameFlags* findFlags() const;
        /** @brief 노드 @p nodeID 를 평가할 문맥입니다. 씨앗은 (진행 번호, 노드)입니다. */
        GameplayContext makeWorld( uint32 nodeID ) const;
        /** @brief Branch 노드의 컴파일된 조건을 평가합니다. 플래그 저장소가 없으면 모든 이름이 0 입니다. */
        bool evaluateCondition( uint32 nodeID ) const;
        /** @brief `_graphPath` 의 그래프를 엽니다. 경로가 비었으면 아무것도 하지 않고, 못 열면 경고합니다. */
        void loadGraphFromPath();
        /** @brief 노드 @p startNodeID 부터 실행합니다(비어 있으면 대화 끝). 지나가는 노드(시작 · 분기 · 행동)는 이어서 돌고, 사람을 기다리거나 끝나면 멈춥니다. 서로를 가리키는 노드는 상한에서 경고하고 끝냅니다. */
        void executeNode( optional<uint32> startNodeID );
        /**
         * @brief 노드 하나를 실행합니다. 이어서 돌 노드가 있으면 true 와 그 id 입니다.
         * @details 모르는 타입은 경고하고 대화를 끝낸다. 대화가 멈춘 채 남지 않게 하려는 것이다.
         */
        [[nodiscard]] bool runNode( optional<uint32> nodeID, optional<uint32>& outNextNodeID );
        /** @brief 사람을 기다리는 노드(대사 · 선택)의 줄을 보이고 알립니다. 실행과 복원이 함께 쓴다. */
        void showNode( const DialogueAssetNode& node );
        /** @brief 기다리는 노드에 들어갈 때 한 번 하는 일(지난 대화 · 본 노드 · 증거 · 곡 · 외침 · 흔들림)입니다. 복원은 부르지 않는다. */
        void enterLine( const DialogueAssetNode& node );
        /** @brief 지난 줄의 음성을 멈추고, @p pNode 가 있으면 그 줄의 음성을 냅니다(화자 얼굴이 있으면 립싱크). 들어갈 때 한 번이다. */
        void playVoice( const DialogueAssetNode* pNode );
        /** @brief 욕설 규칙이 꺼진 기기면 @p inoutText(키 · 원문)를 가린 글로 바꿉니다. 바꿨으면 true 입니다. */
        static bool maskLine( string& inoutText );
        /** @brief 지난 줄의 표정을 되돌리고, @p pNode 가 있으면 그 줄의 표정을 겁니다. 줄이 보이는 동안의 상태라 복원도 다시 건다. */
        void holdExpression( const DialogueAssetNode* pNode );
        /** @brief @p object 의 얼굴 컴포넌트입니다. 오브젝트나 얼굴이 없으면 nullptr 입니다. */
        FacialAnimationComponent* findFace( GameObjectHandle object ) const;
        /** @brief 틀린 제시 하나를 적고 신뢰를 @p penalty 만큼 잃습니다. 신뢰가 없으면 게임 오버 노드를 실행합니다. */
        void loseTrust( int32 penalty );
        /** @brief 지금 글의 타자 출력을 처음부터 시작합니다. */
        void restartReveal();
        void revealAll() { _revealProgress = static_cast<float32>( _revealTotal ); }
        /** @brief 타자 출력을 진행하고 화자의 타자 소리를 냅니다. */
        void stepReveal( GameSeconds deltaTime );
        /** @brief Check 노드의 주사위 판정입니다. 성공한 판정과 다시 굴릴 수 없는 실패는 앞 결과를 그대로 씁니다. */
        bool rollCheck( const DialogueAssetNode& node );
        /** @brief 지금 노드가 Statement 이면 그 노드, 아니면 nullptr 입니다. */
        const DialogueAssetNode* findCurrentStatement() const;
        /** @brief 노드를 지나 다음 노드의 id 입니다. 노드가 그새 사라졌거나 다음이 없으면 비어 있습니다. */
        optional<uint32> findNextNode( uint32 nodeID, const DialogueStepInput& input ) const;
        /** @brief 상태를 Finished 로 두고 `_onFinished` 를 부릅니다. */
        void finishDialogue();
        /** @brief `_onFinished` 를 사본으로 부릅니다. 핸들러가 안에서 구독을 놓아도 부르는 델리게이트는 산다. */
        void notifyFinished();
        void executeAction( uint32 nodeID, string actionCommand );
        /**
         * @brief `_bPostSubtitles` 면 줄을 자막으로 보내고, `_onLine` 을 사본으로 부릅니다. 핸들러가 그 안에서 진행시켜도 안전합니다.
         * @details 델리게이트가 받는 `const string&` 가 이 객체의 멤버를 그대로 가리키면,
         *          핸들러가 `advance()` 나 `stopDialogue()` 를 부르는 순간 자기가 받은 참조가 바뀌거나 비워진다.
         *          대화 UI 에서 가장 흔한 사용법이 바로 그것이다.
         */
        void notifyLine();
        /** @brief `_onChoices` 를 사본으로 부릅니다. 핸들러가 돌면서 `selectChoice()` 를 불러도 됩니다. */
        void notifyChoices();
        /** @brief 자막을 보낼 곳입니다(테스트가 준 창구, 없으면 엔진 서비스, 전용 서버는 nullptr). */
        ISubtitleSink* findSubtitleSink() const;
        /** @brief 이 러너가 올린 자막 줄이 있으면 내립니다 — 다음 줄 · 대화 끝 · 건너뛰기에서 앞 줄이 읽기 시간만큼 남지 않게 한다(언리얼 대화의 자막 종료). */
        void removePostedSubtitle();

        /** @brief `getRevealedText` 가 마지막으로 푼 글과 그 입력입니다. */
        struct RevealedTextCache
        {
            string _source{};
            string _text{};
            uint32 _shownCount{ 0 };
            uint32 _textRevision{ 0 };
        };

    private:
        PROPERTY( Transient )
        DialogueGraphAsset _graph;
        PROPERTY( Transient )
        vector<DialogueCompiledNode> _listCompiled;
        GameFlags*                   _pFlags;
        PROPERTY( Transient )
        GameplayContext _world;
        PROPERTY( Category = "Dialogue", DisplayName = "Listener", Tooltip = "Player object whose reputation and quests the conditions read; a game mode may set it at talk time" )
        GameObjectHandle _listener{};
        ISubtitleSink*   _pSubtitleSinkOverride; ///< 자막을 보낼 곳(테스트), nullptr 이면 엔진 서비스
        PROPERTY( Transient )
        string _currentSpeaker;
        PROPERTY( Transient )
        string _currentText;
        PROPERTY( Transient )
        vector<string>                          _listCurrentChoice;
        DelegateSlot<OnDialogueLineDelegate>    _onLine;
        DelegateSlot<OnDialogueChoicesDelegate> _onChoices;
        DelegateSlot<OnDialogueEventDelegate>   _onEvent;
        DelegateSlot<DialogueFinishedDelegate>  _onFinished;
        PROPERTY( CustomState )
        DeferredStateRestore _restore; ///< 그래프를 열기 전에 받은 복원 바이트
        PROPERTY( RuntimeState )
        DialogueRunnerState _state{ DialogueRunnerState::Idle };
        PROPERTY( RuntimeState )
        uint32 _currentNodeID{ 0 };
        PROPERTY( Transient )
        uint32 _currentSpeakerID;
        /** @brief 노드에 들어가거나 대화를 멈출 때마다 늘어납니다. Action 핸들러가 그 안에서 대화를 옮겼는지 봅니다. */
        PROPERTY( RuntimeState )
        uint32 _transitionSerial{ 0 };
        PROPERTY( Transient )
        GameObjectHandle _voiceObject; ///< 지금 음성을 말하는 화자 얼굴의 오브젝트
        PROPERTY( Transient )
        SoundPlayingID _narrationPlayingID{}; ///< 얼굴 없는 화자의 음성 재생 번호
        PROPERTY( Transient )
        GameObjectHandle _expressionObject; ///< 지난 줄의 표정을 받은 화자 — 다음 줄 · 대화 끝에 되돌린다
        PROPERTY( Transient )
        hashed_string _expressionName;
        PROPERTY( Transient )
        uint32 _postedSubtitleID; ///< 이 러너가 올려 아직 내리지 않은 자막 줄 번호(`ISubtitleSink::postSubtitle`). 0 이면 없다
        PROPERTY( RuntimeState )
        DialogueRecord _record{};
        PROPERTY( RuntimeState )
        DialoguePlaybackMode _mode{ DialoguePlaybackMode::Manual };
        PROPERTY( RuntimeState )
        Countdown _choiceTimer{}; ///< 선택 제한 시간(글이 다 나온 뒤 흐른다)
        PROPERTY( RuntimeState )
        DeterministicRandom32 _checkRandom{};
        PROPERTY( RuntimeState )
        bool _bSeenBefore{ false }; // NOLINT(sw-bool-flag): 상태 칸이다. 지금 줄을 전에 본 적 있는지(빨리 넘기기)
        PROPERTY( Transient )
        hashed_string _currentPose{};
        PROPERTY( Transient )
        uint32 _revealTotal{ 0 }; ///< 지금 글의 글자(코드 포인트) 수
        PROPERTY( Transient )
        float32 _revealProgress{ 0.0f };
        PROPERTY( Transient )
        mutable RevealedTextCache _revealedText{};
        PROPERTY( Transient, ReadOnly, Watch = "Dialogue.VoicedTypeSounds", Tooltip = "Type sounds played with the voice chosen by the speaker's appearance" )
        uint32 _voicedTypeSoundCount{ 0 };
        PROPERTY( Transient )
        Countdown _autoTimer{};
        PROPERTY( Transient )
        float32      _tickDeltaSeconds{ 0.0f }; ///< 이번 틱의 시간(틱 뒤 `update` 가 읽는다)
        Subscription _usedSubscription{};       ///< 같은 오브젝트의 상호작용 완료 구독(말 걸기)
        PROPERTY( Transient )
        Countdown _shoutTimer{}; ///< 외침 · 집중선이 화면에 남는 시간
        PROPERTY( Transient )
        string _shoutText{};
        PROPERTY( Transient )
        bool _bPerceiving{ false }; // NOLINT(sw-bool-flag): 상태 칸이다. 거짓말 버릇 집중
        PROPERTY( Transient )
        hashed_string _inspected{};
        PROPERTY( Transient )
        float32 _inspectYaw{ 0.0f };
        PROPERTY( Transient )
        float32 _inspectPitch{ 0.0f };
    };
} // namespace sw
