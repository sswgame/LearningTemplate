/**
 * @file DialogueGraphAsset.h
 * @brief 에디터와 런타임이 함께 쓰는 대화 그래프 XML 에셋입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/MemoryTag.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Audio/Interface/AudioPlayableAsset.h"
#include "Engine/Base/EngineFwd.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/GraphCommentBox.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Gameplay/Behavior/FlagName.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AbsolutePath;
    class DiskPath;
    class ValidationContext;

    /**
     * @brief 대화 노드 타입입니다. 파일에는 열거자 이름(`"Choice"`)으로 적힙니다.
     * @details 종류를 추가하면 `kArrDialogueNodeInfo` 에 항목 하나와 `DialogueRunnerComponent::runNode` 의 case 하나를 추가한다.
     *          테이블은 static_assert 가, 러너의 switch 는 -Wswitch-enum 오류가 누락을 알려 준다.
     */
    ENUM()
    enum class DialogueAssetNodeType : uint8
    {
        Start = 0,
        Dialogue,
        Choice,
        Branch,
        Action,
        End,
        Statement, /**< 증언 한 문장입니다. 추궁(Press)하거나 증거를 내밀(Present) 수 있습니다. */
        Check,     /**< 주사위 판정입니다. d20 + 능력치 플래그 >= 난이도면 참 핀으로 갑니다. */
        Count,     /**< 표식입니다. 노드 타입이 아닙니다. */
    };

    /** @brief 주사위 판정의 유리 · 불리입니다(주사위를 두 번 굴려 하나를 고른다). */
    ENUM()
    enum class DialogueRollMode : uint8
    {
        Normal = 0,
        Advantage,    /**< 큰 눈 */
        Disadvantage, /**< 작은 눈 */
    };

    /** @brief 노드가 다음으로 넘어가려면 필요한 조건입니다. 런타임 러너와 에디터 미리보기가 같은 값을 봅니다. */
    ENUM()
    enum class DialogueNodeFlow : uint8
    {
        PassThrough, /**< 입력 없이 곧바로 다음 노드로 갑니다. */
        WaitAdvance, /**< 대사를 보이고 진행 입력을 기다립니다. */
        WaitChoice,  /**< 선택지를 보이고 고를 때까지 기다립니다. */
        Condition,   /**< 조건식 결과로 다음 노드를 고릅니다. 러너는 식을 평가하고, 미리보기에서는 사용자가 참이나 거짓을 고릅니다. */
        Finish,      /**< 대화가 끝납니다. */
    };

    /** @brief 노드의 출력 핀 형태입니다. `DialogueGraphAsset::findNextNodeID` 가 다음 노드를 찾는 규칙도 이 값의 줄(`DialogueGraphAsset::getOutputInfo`)이 정합니다. */
    ENUM()
    enum class DialogueNodeOutput : uint8
    {
        None,      /**< 출력 핀이 없습니다. 다음 노드는 없습니다. */
        Next,      /**< 기본 출력 핀(`kPinOffsetOut`) 하나입니다. */
        Branch,    /**< 참 핀과 거짓 핀이 있습니다. 연결되지 않은 쪽은 기본 출력 핀으로 갑니다. */
        Choice,    /**< 선택지마다 핀이 하나씩 있습니다. 연결되지 않은 선택지는 기본 출력 핀으로 갑니다. */
        Testimony, /**< 기본 출력(다음 문장) · 추궁 · 제시 성공 핀입니다. 추궁 · 제시 핀은 연결되지 않으면 그 행동이 없습니다. */
        Count,     /**< 표식입니다. 핀 형태가 아닙니다. */
    };

    /** @brief 노드의 화자 칸이 이 값이면 화자가 없습니다. */
    inline constexpr uint32 kDialogueNoSpeaker = 0;

    /**
     * @brief 대화 그래프의 화자 하나입니다. 노드는 화자를 이 id 로 가리킨다.
     * @details 이름은 표시용(현지화 키 또는 글)이고 씬 오브젝트를 찾는 데 쓰지 않는다 — 어느 오브젝트가 그 화자인지는 그래프를 돌리는 쪽(러너의 화자 표)이 정한다.
     *          시퀀서 바인딩(`SequenceBinding`)과 같은 나눔이다(언리얼 Dialogue Wave 의 Speaker 와 씬 액터의 연결, 유니티 Timeline 바인딩).
     */
    REFLECT()
    struct SW_API DialogueSpeaker
    {
        REFLECT_BODY();

        PROPERTY( Required, Meta = "Localizable", Tooltip = "Display name or localization key (not used to find scene objects)" )
        string _name;
        PROPERTY( Required, Min = 1, Tooltip = "Speaker id the nodes refer to, unique in the graph and 1 or more" )
        uint32 _id{ kDialogueNoSpeaker };
        PROPERTY( Min = 0, Tooltip = "Typewriter speed in characters per second (0: the whole line at once)" )
        float32 _charsPerSecond{ 30.0f };
        PROPERTY( Tooltip = "Sound event played while this speaker's line is being typed" )
        hashed_string _typeSound{};
    };

    /** @brief 법정 기록의 증거(또는 인물) 하나입니다. 설명은 개정마다 한 줄이며 다시 얻으면 새 설명이 보입니다. */
    REFLECT()
    struct SW_API DialogueRecordItem
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Evidence id, unique in the graph" )
        hashed_string _id{};
        PROPERTY( Required, Meta = "Localizable", Tooltip = "Display name or localization key" )
        string _name;
        PROPERTY( Required, Meta = "Localizable", Tooltip = "Description per revision; the first is the description when it is first obtained" )
        vector<string> _listDescription;
        PROPERTY( Tooltip = "3D examine: yaw in degrees at which the hidden detail faces the viewer" )
        float32 _detailYaw{ 0.0f };
        PROPERTY( Tooltip = "3D examine: pitch in degrees at which the hidden detail faces the viewer" )
        float32 _detailPitch{ 0.0f };
        PROPERTY( Min = 0, Tooltip = "3D examine: how many degrees off still counts (0: no hidden detail)" )
        float32 _detailTolerance{ 0.0f };
        PROPERTY( Min = 0, Tooltip = "3D examine: description revision the hidden detail gives" )
        int32 _detailRevision{ 0 };
    };

    /** @brief 대화 그래프 노드입니다. id 와 종류는 파일에 반드시 적습니다(`PROPERTY( Required )`). */
    REFLECT()
    struct SW_API DialogueAssetNode
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Node id, unique in the graph and 1 or more" )
        uint32 _id{ 0 };
        PROPERTY( Required, Tooltip = "Node type" )
        DialogueAssetNodeType _type{ DialogueAssetNodeType::Dialogue };
        PROPERTY( Tooltip = "Choice node: the speaker remembers what was chosen" )
        bool _bRemember{ false };
        PROPERTY( Tooltip = "Check node: a failed check is never retried (off: retried once the skill value has risen)" )
        bool _bOneShot{ false };
        PROPERTY( Tooltip = "Check node: advantage or disadvantage" )
        DialogueRollMode _checkEdge{ DialogueRollMode::Normal };

        /** @brief 화자(`DialogueGraphAsset::_listSpeaker` 의 id)입니다. 0 은 화자 없음이다. 이름으로 씬 오브젝트를 찾지 않는다 — 어느 오브젝트인지는 러너의 화자 표가 정한다. */
        PROPERTY( Tooltip = "Speaker id of the graph's speaker list (0: no speaker)" )
        uint32 _speaker{ kDialogueNoSpeaker };
        PROPERTY( Min = 0, Tooltip = "Camera shake amplitude when the line shows (0: none)" )
        float32 _shake{ 0.0f };
        PROPERTY( Tooltip = "Line text or localization key" )
        string _text;
        PROPERTY( Tooltip = "Condition expression the Branch node evaluates, for example hasKey && weather(rain); flags must be declared in the pack's *.flags.xml" )
        string _condition;
        PROPERTY( Tooltip = "Registered action the Action node calls, for example flag.set(hasKey, 1)" )
        string _actionCommand;
        /** @brief Choice 노드의 선택지입니다. 순서가 곧 핀 번호입니다. */
        PROPERTY( Tooltip = "Choices of the Choice node; the order is the pin number" )
        vector<string> _listChoice;
        PROPERTY( Units = s, Tooltip = "Choice node: seconds to answer; when it runs out the default Out pin is taken as silence (0: no limit)" )
        Duration _timeLimit{};
        PROPERTY( Tooltip = "Statement node: evidence that contradicts this testimony (empty: none)" )
        hashed_string _evidence{};
        PROPERTY( Tooltip = "Statement node: id of another statement that contradicts this one (0: none)" )
        uint32 _conflictNode{ 0 };
        PROPERTY( Min = 1, Tooltip = "Statement node: trust lost when the wrong evidence is presented here" )
        int32 _penalty{ 1 };
        PROPERTY( Tooltip = "Evidence added to the court record when the node is entered (Dialogue and Statement nodes)" )
        hashed_string _grant{};
        PROPERTY( Min = 0, Tooltip = "Revision of the granted evidence description" )
        int32 _grantRevision{ 0 };
        PROPERTY( Tooltip = "Check node: total (d20 + skill) needed to succeed; 20 on the die always succeeds, 1 always fails" )
        int32 _checkDifficulty{ 10 };
        PROPERTY( Tooltip = "Check node: flag that holds the skill value added to the roll (empty: no modifier)" )
        FlagName _checkStat{};
        PROPERTY( Tooltip = "Pose (portrait) of the speaker while this line shows" )
        hashed_string _pose{};
        PROPERTY( Tooltip = "Music asset that starts with this line" )
        AssetRef<AudioPlayableAsset> _music;
        PROPERTY( Tooltip = "Sound asset played once with this line (objection shout)" )
        AssetRef<AudioPlayableAsset> _shoutSound;
        PROPERTY( Tooltip = "Voice recording of this line; the speaker's face lip-syncs it (played as a plain sound when the speaker has no face)" )
        AssetRef<AudioPlayableAsset> _voice;
        PROPERTY( Tooltip = "Facial expression the speaker holds while this line shows (empty: none)" )
        hashed_string _expression{};
        PROPERTY( Meta = "Localizable", Tooltip = "Interjection shown big with speed lines when the line shows (empty: none)" )
        string _shout;
        PROPERTY( Min = 0, Tooltip = "Statement node: locks of the listener's mind still closed at this line (0: not a mind lock)" )
        int32 _locks{ 0 };
        PROPERTY( Min = 0, Tooltip = "Trust restored when the line shows (up to the maximum)" )
        int32 _trustRestore{ 0 };
        PROPERTY( Min = 0, Max = 1, Tooltip = "Statement node: the tic starts at this share of the typed line" )
        float32 _tellFrom{ 0.0f };
        PROPERTY( Min = 0, Max = 1, Tooltip = "Statement node: the tic ends at this share of the typed line (not above the start: no tic)" )
        float32 _tellTo{ 0.0f };
        /** @brief 그래프 에디터에서의 노드 위치입니다. */
        PROPERTY( Tooltip = "Node position in the graph editor" )
        float2 _position{ 40.0f, 40.0f };

        /** @brief 종류 표(`kArrDialogueNodeInfo`)의 기본값(본문, 선택지)으로 채운 새 노드를 만듭니다. */
        static DialogueAssetNode make( DialogueAssetNodeType type, uint32 nodeID );
    };

    /** @brief 늘 있는 출력 핀 하나입니다. */
    struct DialogueOutputPin
    {
        const utf8* _pLabel{ nullptr };         /**< 에디터가 핀 옆에 그리는 글입니다. */
        uint32      _offset{ 0 };               /**< 핀 오프셋입니다(`DialogueGraphAsset::kPinOffsetOut` …). */
        bool        _bConditionAnswer{ false }; /**< 조건식의 답(참 · 거짓)마다의 핀입니다. */
        bool        _bWhenMet{ false };         /**< 조건식의 답마다의 핀이면, 조건이 참일 때 고르는 쪽입니다. */
    };

    /** @brief 노드 하나를 지날 때 필요한 입력입니다. 노드의 `DialogueNodeFlow` 가 어느 필드를 읽을지 정합니다. */
    struct DialogueStepInput
    {
        optional<int32> _choiceIndex;            /**< `WaitChoice` 노드에서 고른 선택지입니다. 비어 있으면 기본 출력 핀으로 갑니다. */
        bool            _bConditionMet{ false }; /**< `Condition` 노드의 조건식 결과입니다. */
        bool            _bPress{ false };        /**< Statement 를 추궁했습니다. */
        bool            _bPresent{ false };      /**< Statement 에 맞는 증거를 내밀었습니다. */
    };

    /** @brief 출력 핀 형태 하나의 핀과 고르는 규칙입니다. 파일 검사, 진행(`DialogueGraphAsset::findNextNodeID`), 에디터 그리기가 모두 이 줄을 읽습니다. */
    struct DialogueOutputInfo
    {
        uint32 ( *_selectPin )( const DialogueStepInput& input ); /**< 입력이 고른 핀의 오프셋입니다. 출력이 없는 형태면 nullptr 입니다. */
        span<const DialogueOutputPin> _listPin;                   /**< 노드마다 늘 있는 핀입니다. */
        bool                          _bPinPerChoice;             /**< 선택지마다 핀이 하나씩 더 있습니다. */
        bool                          _bFallbackToOut;            /**< 고른 핀이 연결되지 않았으면 기본 출력 핀으로 갑니다. */
    };

    /** @brief 노드 종류 하나의 특성입니다. 이름, 핀, 진행 방식, 편집 필드, 기본값이 모두 이 항목에 있습니다. */
    struct DialogueNodeInfo
    {
        const utf8*        _pName;                       /**< 화면 이름입니다(파일의 종류 이름은 열거자 이름이다). */
        const utf8*        _pDefaultBody;                /**< 새 노드의 본문입니다. `_pBodyField` 칸에 들어갑니다. */
        float4             _color;                       /**< 그래프 노드 머리 색입니다. */
        DialogueNodeFlow   _flow;                        /**< 다음으로 넘어가는 방식입니다. */
        DialogueNodeOutput _output;                      /**< 출력 핀 형태입니다. */
        string DialogueAssetNode::* _pBodyField;         /**< 편집하는 본문 칸(대사 · 조건식 · 동작)입니다. 본문이 없으면 nullptr 입니다. */
        bool                        _bHasInputPin;       /**< 입력 핀이 있는지입니다. */
        bool                        _bHasSpeaker;        /**< 화자 필드를 편집하는지입니다. */
        bool                        _bAddable;           /**< 에디터 추가 메뉴에 보이는지입니다. Start 는 그래프마다 하나뿐이라 보이지 않습니다. */
        uint8                       _defaultChoiceCount; /**< 새 노드에 넣을 선택지 수입니다. */
    };

    /**
     * @brief 노드 종류 테이블입니다. 종류마다 항목이 하나이고, 순서는 `DialogueAssetNodeType` 값 순서입니다.
     * @details 에셋 이름 해석, 런타임 진행(`DialogueGraphAsset::findNextNodeID`), 에디터 그리기, 추가 메뉴, 인스펙터가 모두 이 테이블을 읽는다.
     */
    inline constexpr auto kArrDialogueNodeInfo = EnumArray<DialogueAssetNodeType, DialogueNodeInfo>::makeKeyed( {
        {    DialogueAssetNodeType::Start,                                           { "Start", "", float4( 0.2f, 0.9f, 0.3f, 1.0f ), DialogueNodeFlow::PassThrough, DialogueNodeOutput::Next, nullptr, false, false, false, 0 }},
        { DialogueAssetNodeType::Dialogue,   { "Dialogue", "Enter dialogue text...", float4( 0.4f, 0.7f, 1.0f, 1.0f ), DialogueNodeFlow::WaitAdvance, DialogueNodeOutput::Next, &DialogueAssetNode::_text, true, true, true, 0 }},
        {   DialogueAssetNodeType::Choice,            { "Choice", "Player options", float4( 0.8f, 0.5f, 1.0f, 1.0f ), DialogueNodeFlow::WaitChoice, DialogueNodeOutput::Choice, &DialogueAssetNode::_text, true, true, true, 2 }},
        {   DialogueAssetNodeType::Branch,   { "Branch", "flag(visited) == 1", float4( 1.0f, 0.8f, 0.2f, 1.0f ), DialogueNodeFlow::Condition, DialogueNodeOutput::Branch, &DialogueAssetNode::_condition, true, false, true, 0 }},
        {   DialogueAssetNodeType::Action,     { "Action", "event(ready)", float4( 0.2f, 0.9f, 0.9f, 1.0f ), DialogueNodeFlow::PassThrough, DialogueNodeOutput::Next, &DialogueAssetNode::_actionCommand, true, false, true, 0 }},
        {      DialogueAssetNodeType::End,                                                    { "End", "", float4( 0.9f, 0.3f, 0.3f, 1.0f ), DialogueNodeFlow::Finish, DialogueNodeOutput::None, nullptr, true, false, true, 0 }},
        {DialogueAssetNodeType::Statement, { "Statement", "Enter testimony...", float4( 1.0f, 0.6f, 0.4f, 1.0f ), DialogueNodeFlow::WaitAdvance, DialogueNodeOutput::Testimony, &DialogueAssetNode::_text, true, true, true, 0 }},
        {    DialogueAssetNodeType::Check,                                             { "Check", "", float4( 0.9f, 0.9f, 0.9f, 1.0f ), DialogueNodeFlow::Condition, DialogueNodeOutput::Branch, nullptr, true, false, true, 0 }},
    } ); // DialogueAssetNodeType 을 늘리고 줄을 잊거나 순서를 틀리면 EnumArray::makeKeyed 이 컴파일을 멈춘다

    /** @brief 대화 그래프 링크입니다. 모든 칸을 파일에 반드시 적습니다(`PROPERTY( Required )`). */
    REFLECT()
    struct SW_API DialogueAssetLink
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Link id, unique in the graph and 1 or more" )
        uint32 _id{ 0 };
        /** @brief 출발 핀 번호입니다(`DialogueGraphAsset::encodePin` 참고). */
        PROPERTY( Required, Tooltip = "Source pin (node id * 100 + pin offset)" )
        uint32 _fromPin{ 0 };
        PROPERTY( Required, Tooltip = "Target pin (node id * 100 + pin offset)" )
        uint32 _toPin{ 0 };
    };

    /**
     * @class DialogueGraphAsset
     * @brief 대화 그래프 XML 입니다. 노드 text 는 로컬라이즈 키로 해석합니다.
     * @details 파일은 리플렉션 구조체로 읽고 쓴다(`ConfigReader::readConfigXMLDocument` — 모르는 속성 · 자식 · 읽지 못한 값 · 모르는 노드 종류 · 빠진 필수 칸은 오류).
     *          키는 PROPERTY 이름(`_listNode`, `_listLink`)이 기준이다. 읽은 뒤 id · 링크 끝점과 핀 · 기다림 없는 고리를 따로 본다(`validate`).
     */
    REFLECT()
    class SW_API DialogueGraphAsset
    {
    public:
        REFLECT_BODY();

        /** @brief 읽는 동안의 할당 태그입니다 — 대사 그래프는 공유 캐시 로더 없이 컴포넌트 · 에디터가 직접 읽는다. */
        static constexpr MemoryTag kMemoryTag = MemoryTag::Script;

        /** @brief 대화 그래프 파일의 접미사입니다. 에디터 종류 등록(`Editor/AssetTypeActions`)이 이 값을 씁니다. */
        static constexpr string_view kExtension = ".dialogue.xml";
        /** @brief 이 에셋 종류의 접미사입니다(종류 표 `AssetTypeRegistry`). */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { kExtension, AssetSuffixRole::Plain },
        };
        /** @brief 이 에셋 종류입니다(등록은 `DialogueGraphAsset.cpp` 의 `SW_ASSET_TYPE`). */
        static constexpr AssetTypeDesc kAssetType{ "DialogueGraphAsset", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };

        /** @brief 노드 타입의 화면 이름을 반환합니다. 모르는 값이면 "Unknown" 입니다. */
        static const utf8* nodeTypeName( DialogueAssetNodeType type );
        /** @brief 노드 타입의 특성 줄입니다. 범위 밖 값이면 nullptr 입니다. */
        static const DialogueNodeInfo* findNodeInfo( DialogueAssetNodeType type );
        /** @brief 출력 핀 형태의 줄입니다. */
        static const DialogueOutputInfo& getOutputInfo( DialogueNodeOutput output );

        // ------------------------------------------------------------------------------
        // 핀 번호 계약: 이 파일이 기준이다.
        //
        // 핀 번호는 `노드 id * kPinScale + 오프셋` 이고 링크의 양 끝으로 디스크에 저장된다.
        // 인코딩과 디코딩을 모두 여기서 한다. 에디터 패널이 오프셋을 따로 가지면 한쪽만 바뀔 때 대화가 조용히 엉뚱한 분기를 탄다.
        // (증상은 "가끔 다른 대사가 나온다" 라서 추적이 어렵다).
        // ------------------------------------------------------------------------------

        /** @brief 핀 번호의 자릿수 기준입니다. 한 노드가 가질 수 있는 핀 오프셋 개수이기도 합니다. */
        static constexpr uint32 kPinScale = 100;
        /** @brief 들어오는 핀의 오프셋입니다. */
        static constexpr uint32 kPinOffsetIn = 1;
        /** @brief 기본으로 나가는 핀의 오프셋입니다. */
        static constexpr uint32 kPinOffsetOut = 2;
        /** @brief Branch 참 핀의 오프셋입니다. */
        static constexpr uint32 kPinOffsetTrue = 3;
        /** @brief Branch 거짓 핀의 오프셋입니다. */
        static constexpr uint32 kPinOffsetFalse = 4;
        /** @brief Statement 추궁 핀의 오프셋입니다. */
        static constexpr uint32 kPinOffsetPress = 5;
        /** @brief Statement 제시 성공 핀의 오프셋입니다. */
        static constexpr uint32 kPinOffsetPresent = 6;
        /** @brief 첫 선택지 핀의 오프셋입니다. 선택지 n 은 여기에 n 을 더한 값입니다. */
        static constexpr uint32 kPinOffsetChoiceBase = 10;
        /** @brief 핀 번호가 uint32 에 담기는 가장 큰 노드 id 입니다(마지막 오프셋까지 더해도 넘지 않는다). */
        static constexpr uint32 kMaxNodeID = ( 0xFFFFFFFFu - ( kPinScale - 1 ) ) / kPinScale;

        /**
         * @brief 노드 id 와 오프셋으로 핀 번호를 만듭니다.
         * @return 오프셋이 `kPinScale` 에 담기지 않거나 노드 id 가 1 ~ `kMaxNodeID` 밖이면 0 입니다.
         *         담기지 않는 오프셋은 자릿수를 넘어 노드 id 를 오염시키고, 너무 큰 노드 id 는 곱이 넘쳐 다른 노드의 핀이 된다.
         */
        static uint32 encodePin( uint32 nodeID, uint32 pinOffset );
        /** @brief 선택지 하나의 핀 번호를 만듭니다. 담기지 않으면 0 입니다. */
        static uint32 encodeChoicePin( uint32 nodeID, int32 choiceIndex );
        /** @brief 노드의 들어오는 핀 번호입니다. 담기지 않으면 0 입니다. */
        static uint32 encodeInputPin( uint32 nodeID ) { return encodePin( nodeID, kPinOffsetIn ); }
        /** @brief 노드의 기본 나가는 핀 번호입니다. 담기지 않으면 0 입니다. */
        static uint32 encodeOutputPin( uint32 nodeID ) { return encodePin( nodeID, kPinOffsetOut ); }
        /** @brief 한 노드가 가질 수 있는 최대 선택지 개수입니다. */
        static constexpr int32 getMaxChoiceCount() { return static_cast<int32>( kPinScale - kPinOffsetChoiceBase ); }

        /** @brief 핀 값(nodeID * kPinScale + offset)에서 노드 id 를 꺼냅니다. kPinScale 보다 작은 값은 핀이 아니라 0 입니다. */
        static uint32 decodePinNodeID( uint32 pin );
        /** @brief 핀 값에서 오프셋을 꺼냅니다. */
        static uint32 decodePinOffset( uint32 pin );

        /** @brief 화자 목록입니다. 노드의 `_speaker` 가 이 id 를 가리킨다. */
        PROPERTY( Tooltip = "Speakers the nodes refer to by id" )
        vector<DialogueSpeaker> _listSpeaker;
        PROPERTY( Tooltip = "Nodes of the graph" )
        vector<DialogueAssetNode> _listNode;
        PROPERTY( Tooltip = "Links between node pins" )
        vector<DialogueAssetLink> _listLink;
        /** @brief 그래프 에디터의 주석 상자입니다(실행에는 쓰지 않는 배치 데이터 — `GraphCommentBox`). */
        PROPERTY( Tooltip = "Comment boxes of the graph editor" )
        vector<GraphCommentBox> _listComment;
        PROPERTY( Tooltip = "Court record entries nodes can grant and testimony can be contradicted with" )
        vector<DialogueRecordItem> _listEvidence;
        PROPERTY( Min = 1, Tooltip = "Trust (penalties allowed) of a cross-examination" )
        int32 _maxTrust{ 5 };
        PROPERTY( Min = 0, Tooltip = "Node the dialogue goes to when trust runs out (required with Statement nodes)" )
        uint32 _gameOverNode{ 0 };

        /** @brief 빈 그래프를 만듭니다. */
        DialogueGraphAsset() = default;

        /** @brief 에셋 id 의 XML 을 읽습니다. OS 경로는 받지 않습니다(`loadFromFile`). 읽지 못하면 false 이고 그래프는 비어 있습니다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /** @brief 디스크 파일의 XML 을 읽습니다. 에셋 id 로 풀지 않습니다(에디터 문서 · 도구 · 테스트용). */
        [[nodiscard]] bool loadFromFile( const DiskPath& diskPath );
        /** @brief XML 파일을 씁니다. */
        [[nodiscard]] bool saveToFile( const AbsolutePath& absPath ) const;
        /** @brief XML 본문을 읽습니다. 틀린 글이면 false 이고 그래프는 비어 있습니다. */
        [[nodiscard]] bool loadFromDetachedText( string_view xml );
        /** @brief XML 본문을 만듭니다(모든 PROPERTY). */
        string toXML() const;

        /** @brief Start 노드를 반환합니다. 없으면 nullptr 입니다. */
        const DialogueAssetNode* findStartNode() const;
        /** @brief id 로 노드를 찾습니다. */
        const DialogueAssetNode* findNode( uint32 nodeID ) const;
        /** @brief id 로 화자를 찾습니다. 없거나 0 이면 nullptr 입니다. */
        const DialogueSpeaker* findSpeaker( uint32 speakerID ) const;
        /** @brief id 로 증거를 찾습니다. 없으면 nullptr 입니다. */
        const DialogueRecordItem* findRecordItem( const hashed_string& evidenceID ) const;
        /** @brief 화자 @p speakerID 의 이름(현지화 키이거나 원문 — 그릴 때 풀린다)입니다. 없으면 빈 글입니다. */
        string getSpeakerName( uint32 speakerID ) const;
        /** @brief 아직 쓰지 않은 화자 id 입니다(지금 가장 큰 id + 1). 에디터가 화자를 더할 때 쓴다. */
        uint32 makeNextSpeakerID() const;

        /** @brief from 노드의 그 핀 오프셋이 가리키는 노드 id 입니다. 연결이 없으면 비어 있습니다. */
        optional<uint32> findLinkedNodeID( uint32 fromNodeID, uint32 pinOffset ) const;
        /** @brief 기본 Out 핀의 다음 노드 id 입니다. */
        optional<uint32> findDefaultNextNodeID( uint32 fromNodeID ) const;
        /**
         * @brief @p node 를 지난 뒤의 다음 노드 id 를 반환합니다. 다음 노드가 없으면(대화 끝) 비어 있습니다.
         * @details 진행 규칙은 이 함수 하나다 — 러너는 노드마다 대사 알림 · 조건 평가 · 명령 실행만 하고, 에디터 미리보기도 이 함수를 불러 미리보기와 게임의 경로가 달라질 수 없다.
         *          고르는 핀은 종류 표의 `DialogueNodeOutput` 이 정한다. 연결되지 않은 선택지와 분기 핀은 기본 출력 핀으로 간다. 표에 없는 종류는 비어 있다.
         */
        optional<uint32> findNextNodeID( const DialogueAssetNode& node, const DialogueStepInput& input ) const;

        /** @brief 노드 · 링크 · 화자 id 가 1 이상이고 겹치지 않는지, 링크 끝이 있는 노드의 있는 핀인지(출력 핀마다 링크 하나), 기다림 없는 고리가 없는지, 노드의 화자가 목록에 있는지 봅니다. 어긋난 줄마다 오류를 남깁니다. */
        void validate( ValidationContext& context ) const;
    };
} // namespace sw
