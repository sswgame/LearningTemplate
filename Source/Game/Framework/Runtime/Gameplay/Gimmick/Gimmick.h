/**
 * @file Gimmick.h
 * @brief 기믹 실행입니다. 정의를 레지스트리로 검증해서 회로를 만들고, 고정 스텝으로 트리거, 연산자, 액추에이터 순서로 평가합니다. 상태는 `GimmickState` 로 저장하고 복원하고 해시합니다.
 * @details 결정적이다. 시간은 `step()`(고정 스텝)으로만 흐르고 벽시계를 읽지 않으며, 평가 순서는 회로를 만들 때 정한 위상 순서 하나뿐이다. 같은 정의와
 *          같은 트리거 입력이면 같은 상태 해시가 나온다. 그래서 롤백 넷코드가 되감아서 다시 돌릴 수 있다. 상태 값 하나를 레벨 세이브(A)와 롤백 · 넷 스냅샷(B)이 함께 쓰고,
 *          바이트로 바꾸는 일은 이 클래스가 하지 않는다(`GimmickState.h`). 실행 중에는 슬롯을 회로 전체의 평평한 목록에 두고, 저장할 때만 노드별로 나눈다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/FixedStepTimer.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Behavior/FlagName.h"

#include "Game/Framework/GameFrameworkExports.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickDef.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickNodeRegistry.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickState.h"

namespace sw
{
    class DebugHUDSectionWriter;
    class GameFlags;
    class StateIO;
    class ValidationContext;
} // namespace sw

namespace sw
{
    /** @brief 저장 상태가 이 회로와 맞는 정도입니다. 값이 클수록 약하게 맞습니다(`Gimmick::loadState` 의 받아들이는 한계로 씁니다). */
    enum class GimmickStateMatch : uint8
    {
        Exact = 0,      ///< 회로의 모든 노드가 저장 상태에 있고 남는 저장 노드도 없다
        NodeSetChanged, ///< 노드가 늘거나 줄었다. 짝이 맞는 노드만 옮기고, 새 노드는 처음 상태, 저장에만 있는 노드는 버린다
        Mismatch        ///< 같은 id 인데 종류, 상태 버전, 슬롯 수가 다르거나 슬롯 값이 범위 밖(`GimmickNodeKind::_pIsStateInRange`)인 노드가 있거나, 저장 상태에 같은 id 가 둘이다. 아무것도 옮기지 않는다
    };

    /** @brief `Gimmick::loadState` 의 결과입니다. */
    struct [[nodiscard]] GimmickStateLoad
    {
        GimmickStateMatch _match{ GimmickStateMatch::Mismatch };
        optional<int32>   _changedNode{};     ///< `Mismatch` 일 때 종류 · 상태 뜻이 바뀌었거나 슬롯 값이 범위 밖인 이 회로의 노드 번호. 저장 상태 자체가 깨졌으면(같은 id 둘) 비어 있다
        bool              _bApplied{ false }; ///< 상태를 옮겼는지. 받아들이는 한계보다 약하게 맞으면 false 이고 회로는 그대로다
    };
} // namespace sw

namespace sw
{
    /** @brief 노드 출력이 바뀐 일 하나입니다(런타임 기믹 디버거가 읽는다 — `Gimmick::collectRecentTransitions`). */
    struct GimmickOutputTransition
    {
        uint32 _stepIndex{ 0 };  ///< 바뀐 스텝(그 스텝을 실행하기 전의 번호)
        int32  _node;            ///< 노드 순서 번호(전이를 적을 때 채운다)
        uint32 _beforeBits{ 0 }; ///< 바뀌기 전 출력 비트
        uint32 _afterBits{ 0 };  ///< 바뀐 뒤 출력 비트
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 만들어진 회로의 매개변수 칸 하나입니다. 값이 있는 칸은 `Gimmick::resolveParam` 만 만든다(선언된 이름만 칸이 된다).
     * @details 기본 생성은 묶기 전의 빈 칸이고, 읽으면 단언으로 멈춘다. 블루프린트 핀처럼 이름은 묶을 때 한 번 대조하고 실행 중에는 번호로 읽는다.
     */
    class GimmickParamSlot
    {
    public:
        GimmickParamSlot() = default;
        bool isBound() const { return _index != constant::invalid_index::kUint32; }

    private:
        friend class Gimmick;
        explicit GimmickParamSlot( uint32 index )
            : _index{ index }
        {
        }

    private:
        uint32 _index{ constant::invalid_index::kUint32 };
    };

    /**
     * @class Gimmick
     * @brief 만들어진 회로 하나입니다. 노드는 정의의 순서 번호로 가리킵니다(`findNode`).
     */
    class SW_GAME_API Gimmick
    {
    public:
        Gimmick();

        /**
         * @brief 정의를 검증하고 회로를 만듭니다. 문제는 하나에서 멈추지 않고 모두 @p context 에 적습니다. 노드의 문제는 출처 id(`_sourceID`)가 그 노드 id 의 해시이고, 회로 전체의 문제는 0 입니다. 문제가 하나라도 있으면 false 를 반환하고 회로는 비어 있습니다.
         * @details 검증 항목은 다음과 같다. 비어 있거나 겹치는 노드 id, 알 수 없는 종류, 알 수 없는 매개변수, 숫자가 아닌 숫자 매개변수, 배선의 알 수 없는 노드와 포트(출력에서 입력 방향),
         *          종류의 초기화가 거절한 매개변수, 지연(Delay)을 지나지 않는 고리, 상태가 담을 수 있는 노드 수(`GimmickState::kMaxNodeCount`)를 넘는 회로이다.
         *          슬롯 수 상한은 종류를 등록할 때 이미 막았다(`GimmickNodeRegistry::registerKind`). 레지스트리는 소유하지 않고 참조만 하므로 회로보다 오래 살아 있어야 한다.
         */
        [[nodiscard]] bool populate( const GimmickDef& def, const GimmickNodeRegistry& registry, ValidationContext& context );
        /** @brief 회로를 만들지 않고 검증만 합니다. 로드할 때와 에디터에서 저장할 때 씁니다. */
        [[nodiscard]] static bool validate( const GimmickDef& def, const GimmickNodeRegistry& registry, ValidationContext& context );
        void                      clear();

        /** @brief 만든 직후의 상태로 되돌립니다. 스텝 번호는 0, 트리거 값은 0 입니다. */
        void resetToInitial();
        /** @brief 한 스텝을 평가합니다. 충격(`addTriggerImpulse`)은 이 스텝이 소비하고 비웁니다. */
        void step();
        /** @brief 시간을 누적해서 고정 스텝을 실행합니다. 실행한 스텝 수를 반환합니다. */
        int32 update( GameSeconds frameTime );
        /** @brief 시간을 누적만 하고 이번에 실행할 스텝 수를 반환합니다. 스텝마다 트리거를 넣고 액추에이터를 적용하는 쪽이 그 수만큼 `step` 을 부릅니다. */
        int32 consumeTime( GameSeconds frameTime );

        /** @brief 트리거의 수준 값(인원, 무게, 거리, 신호)을 넣습니다. 다음 스텝부터 반영됩니다. */
        void setTriggerValue( int32 node, float32 value );
        /** @brief 트리거에 충격(피해, 사용 횟수)을 더합니다. 다음 스텝이 한꺼번에 소비합니다. */
        void addTriggerImpulse( int32 node, float32 amount );
        /** @brief 무버가 따라갈 경로의 길이를 지정합니다. 상태가 아니라 배치 정보이므로 저장하지 않습니다. */
        void setPathLength( int32 node, float32 length );

        /** @brief id 의 노드 번호입니다. 없으면 비어 있습니다. */
        optional<int32>        findNode( const hashed_string& id ) const;
        int32                  getNodeCount() const { return static_cast<int32>( _listNode.size() ); }
        const GimmickNodeKind& getKind( int32 node ) const { return *_listNode[static_cast<size_t>( node )]._pKind; }
        const hashed_string&   getNodeID( int32 node ) const { return _listNode[static_cast<size_t>( node )]._id; }
        uint32                 getOutputBits( int32 node ) const { return _listNode[static_cast<size_t>( node )]._outputBits; }
        bool                   getOutput( int32 node, int32 port ) const { return port >= 0 && ( getOutputBits( node ) & ( 1u << static_cast<uint32>( port ) ) ) != 0; }
        /**
         * @brief 노드 @p node 의 출력 @p name 의 포트 번호입니다. 종류가 선언하지 않은 이름이면 비어 있습니다.
         * @details 틱마다 읽는 쪽은 회로를 묶을 때 한 번 찾아 두고(`resolveParam` 과 같은 자리, 언리얼 FName 을 미리 풀어 두는 것) 번호로 읽는다.
         *          번호는 종류의 출력 표 순서라 이 회로를 다시 만들기(`populate` · `clear`) 전까지만 쓸 수 있다.
         */
        [[nodiscard]] optional<int32> resolveOutput( int32 node, const hashed_string& name ) const;
        /** @brief 이름으로 출력을 읽습니다. 알 수 없는 포트이면 false 입니다. 이름을 매번 찾으므로 테스트 · 도구용이고, 틱 경로는 `resolveOutput` 번호로 읽는다. */
        bool getOutput( int32 node, const hashed_string& port ) const
        {
            const optional<int32> portIndex = resolveOutput( node, port );
            return portIndex.has_value() && getOutput( node, *portIndex );
        }
        /**
         * @brief 지금 스텝에 출력 `listPortByNode[node]`(포트 번호)가 켜진 노드를 노드 순서로 @p inoutListNode 뒤에 붙입니다(음수 칸 · 목록 밖 노드는 건너뛴다).
         * @details 스텝마다 부르면 목록이 (스텝, 노드) 순서가 된다 — 회로 컴포넌트가 한 틱의 펄스 작동기(스폰 · 소리 · 피해 틱)를 틱 뒤에 그 순서로 한 번에 돌리는 자리.
         */
        void appendRaisedOutputs( const vector<int32>& listPortByNode, vector<int32>& inoutListNode ) const;
        /** @brief 액추에이터가 오브젝트에 적용하는 값입니다. 상태 float[0] 이며 열림, 거리, 높이, 각도를 나타냅니다. 실수 상태가 없으면 0 입니다. */
        float32 getActuatorValue( int32 node ) const;
        float32 getFloatState( int32 node, int32 slot ) const;
        int32   getIntState( int32 node, int32 slot ) const;
        /**
         * @brief 노드 @p node 의 매개변수 @p name 의 칸입니다. 종류가 선언하지 않은 이름이면 비어 있습니다.
         * @details 읽는 쪽은 회로를 묶을 때 이름마다 한 번 찾고, 못 찾으면 오류로 멈춘다(`GimmickComponent::resolveNodeBindings`). 그 뒤에는 칸으로만 읽으므로 이름 오타가 기본값에 가려지지 않는다.
         *          칸은 이 회로를 다시 만들기(`populate` · `clear`) 전까지만 쓸 수 있다.
         */
        [[nodiscard]] optional<GimmickParamSlot> resolveParam( int32 node, const hashed_string& name ) const;
        float32                                  getParamNumber( GimmickParamSlot slot ) const;
        float3                                   getParamVector( GimmickParamSlot slot ) const;
        const string&                            getParamText( GimmickParamSlot slot ) const;
        /** @brief 플래그 매개변수(`GimmickParamKind::Flag`)의 선언된 플래그입니다. 다른 형식의 칸이면 빈 플래그입니다. */
        const FlagName& getParamFlag( GimmickParamSlot slot ) const;

        /**
         * @brief 상태 전체를 씁니다. 스텝 번호, 누적 시간, 노드마다 id, 종류, 상태 버전, 출력, 지난 입력, 트리거 값, 상태 슬롯이 들어 있습니다.
         * @details @p outState 의 목록 용량을 이어 쓰므로, 틱마다 같은 값에 쓰면 새로 할당하지 않는다.
         */
        void saveState( GimmickState& outState ) const;
        /**
         * @brief 저장 상태를 노드 id 로 짝지어 옮깁니다. 짝이 맞는 정도(`GimmickStateMatch`)가 @p weakestAccepted 보다 약하면 아무것도 바꾸지 않습니다.
         * @details 롤백과 넷 스냅샷(같은 빌드, 같은 회로)은 `Exact` 만, 레벨 세이브와 씬처럼 회로 데이터가 그 뒤에 바뀌었을 수 있는 것은 `NodeSetChanged` 까지 받는다.
         *          `Mismatch` 는 어떤 한계로도 받지 않는다. 받지 않은 결과를 무엇으로 볼지는 부르는 쪽이 정한다(`GimmickComponent::applySavedState`).
         */
        GimmickStateLoad loadState( const GimmickState& state, GimmickStateMatch weakestAccepted );
        /**
         * @brief 상태(`saveState` 와 같은 칸)를 상태 바이트로 쓰거나 읽습니다. 회로를 품은 규칙 상태(던전 장치)가 `io.value( _circuit )` 로 싣습니다.
         * @details 읽기는 끝까지 맞은 뒤 `loadState( …, NodeSetChanged )` 로 옮긴다. 세이브 뒤 회로 데이터에 노드가 늘거나 줄어도 이어지고, `Mismatch` 는 거절한다.
         */
        void serializeState( StateIO& io );
        /** @brief 상태의 64 비트 해시입니다. 스키마 결합형 바이트(`LayoutSerializer::write`)의 FNV-1a 입니다. 같은 입력이면 같은 값이 나오므로 결정성 검증과 비동기 감지에 씁니다. */
        uint64 computeStateHash() const;

        /**
         * @brief 최근 출력 전이(오래된 것부터)를 @p outListTransition 에 채웁니다(먼저 비운다). 고정 용량 `kTransitionCapacity` — 넘으면 오래된 것이 밀린다.
         * @details 상태가 아니라 진단이다(저장 · 해시 · 롤백에 들지 않는다). 기록은 스텝이 이미 계산한 출력과 지난 출력을 비교할 뿐이라 비용이 노드당 비교 하나다.
         */
        void collectRecentTransitions( vector<GimmickOutputTransition>& outListTransition ) const;
        /** @brief 노드 @p node 로 들어오는 입력 비트(지난 스텝 값)입니다. */
        uint32 getPreviousInputBits( int32 node ) const { return _listNode[static_cast<size_t>( node )]._previousInputBits; }
        /** @brief 트리거 노드의 지금 수준 값입니다. */
        float32 getTriggerValue( int32 node ) const { return _listNode[static_cast<size_t>( node )]._triggerValue; }

        /**
         * @brief 런타임 기믹 디버거(HUD 섹션 `circuit`)의 줄을 씁니다 — 읽기만 한다. 노드마다 켜진 출력 · 입력 포트 이름과 트리거 · 액추에이터 값, 그 아래 최근 출력 전이(스텝 · 노드 · 전 → 후).
         * @details 편집 패널(`GimmickGraphPanel`)은 저작 도구로 두고 실행 상태는 여기서 본다. 일시정지 · 한 스텝은 기존 플레이 제어를 쓴다(별도 실행 상태를 만들지 않는다).
         *          개발 전용이다. 본문은 `Dev/GimmickDebugLines.cpp` 에 있어 배포 구성에는 정의가 없다.
         */
        void writeDebugLines( DebugHUDSectionWriter& writer, uint32 maxLines ) const;
        /** @brief 최근 출력 전이 기록의 용량입니다. */
        static constexpr uint32 kTransitionCapacity = 16;

        bool    isBuilt() const { return _listNode.empty() == false; }
        uint32  getStepIndex() const { return _stepIndex; }
        float32 getStepTime() const { return _stepTime; }

    private:
        /** @brief 노드 하나의 실행 정보입니다. */
        struct NodeRuntime
        {
            hashed_string          _id{};
            const GimmickNodeKind* _pKind{ nullptr };
            uint32                 _paramStart{ 0 };
            uint32                 _floatStart{ 0 };
            uint32                 _intStart{ 0 };
            uint32                 _wireStart{ 0 }; ///< 이 노드로 들어오는 배선(`_listInputWire`)의 시작 위치
            uint32                 _wireCount{ 0 };
            uint32                 _outputBits{ 0 };
            uint32                 _previousInputBits{ 0 };
            uint32                 _connectedInputBits{ 0 };
            float32                _triggerValue{ 0.0f };
            float32                _triggerImpulse{ 0.0f };
            float32                _pathLength{ 0.0f };
        };

        /** @brief 노드로 들어오는 배선 하나입니다. */
        struct InputWire
        {
            uint32 _sourceNode{ 0 };
            uint8  _sourcePort{ 0 };
            uint8  _targetPort{ 0 };
            uint8  _bInvert{ SW_FALSE };
        };

        uint32             gatherInputs( const NodeRuntime& node ) const;
        GimmickNodeContext makeContext( NodeRuntime& node );
        /** @brief `populate` 1 단계입니다. 노드의 id, 종류, 매개변수를 읽고 상태 슬롯을 나눠 줍니다. */
        void populateNodes( const GimmickDef& def, const GimmickNodeRegistry& registry, ValidationContext& context );
        /** @brief `populate` 2 단계입니다. 배선을 받는 노드 순서대로 모읍니다. 같은 입력에 여러 배선이 오면 OR 로 처리합니다. */
        void populateWires( const GimmickDef& def, ValidationContext& context );
        /** @brief `populate` 3 단계입니다. 종류의 초기화가 매개변수를 해석해 처음 상태를 채웁니다. 틀린 이름이나 형식은 여기서 거절합니다. */
        void initializeNodeStates( const GimmickDef& def, ValidationContext& context );
        /**
         * @brief `populate` 4 단계입니다. 평가 순서를 정합니다.
         * @details 고리를 끊는 노드(지연)가 먼저이고, 나머지는 위상 순서입니다. 위상 순서가 같으면 정의 순서를 따릅니다.
         *          남는 노드가 있으면 지연 없는 고리가 있다는 뜻이라 오류로 알립니다.
         */
        void computeEvaluationOrder( const GimmickDef& def, ValidationContext& context );
        /** @brief 저장 노드 하나를 이 회로의 @p nodeIndex 노드에 옮깁니다. 종류와 슬롯 수는 부르는 쪽이 이미 대조했습니다. */
        void writeNode( size_t nodeIndex, const GimmickNodeState& state );
        /** @brief 같은 회로가 쓴 상태(노드 순서가 같음)를 그대로 옮깁니다. `resetToInitial` 과 `loadState` 가 씁니다. */
        void copyState( const GimmickState& state );

    private:
        vector<NodeRuntime>       _listNode;
        vector<InputWire>         _listInputWire;
        vector<GimmickParamValue> _listParam;
        vector<float32>           _listFloatState;
        vector<int32>             _listIntState;
        vector<uint32>            _listOrder; ///< 평가 순서. 고리를 끊는 노드가 먼저 온다
        GimmickState              _initialState;
        FixedStepTimer            _timer;
        uint32                    _stepIndex;
        float32                   _stepTime;
        GimmickOutputTransition   _arrTransition[kTransitionCapacity]; ///< 최근 출력 전이 고리(진단 — 상태가 아니다)
        uint32                    _transitionCount;                    ///< 기록한 전이의 누계(고리의 다음 칸은 `% kTransitionCapacity`)
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 회로의 `Flag` 노드 하나와 그 게임 플래그 이름입니다. 회로를 돌리는 쪽(던전 장치, 생존 공포 순서 퍼즐, 씬 `GimmickComponent`)이 모두 이것으로 플래그를 쓴다.
     * @details 플래그의 주인은 회로다. 스텝 뒤에 플래그를 On 출력 수준에 맞추므로, 다른 곳에서 바꾼 값은 다음 맞춤에서 회로 값으로 돌아간다(소스 엔진 env_global 이 전역 상태를 쥐는 자리).
     */
    struct SW_GAME_API GimmickFlagBinding
    {
        int32    _node{ 0 };
        FlagName _flag{};

        /** @brief 플래그를 노드의 On 출력에 맞춥니다. 값을 바꿨으면 true 입니다(알림을 낼 자리). */
        bool apply( const Gimmick& circuit, GameFlags& flags ) const;
        /**
         * @brief @p circuit 의 `Flag` 노드를 노드 순서로 모읍니다. 플래그 이름은 회로를 읽을 때 선언과 대조됐다.
         * @return `Flag` 종류가 매개변수 `flag` 를 선언하지 않았으면(종류 등록의 잘못) 노드마다 @p context 에 오류를 적고 nullopt 입니다(출처 id 는 노드 id 의 해시, `populate` 와 같다).
         *         반만 묶인 목록은 내지 않으므로 받은 쪽은 그 회로를 돌리지 않는다. 보고(`report`)는 받은 쪽이 한다.
         */
        [[nodiscard]] static optional<vector<GimmickFlagBinding>> collect( const Gimmick& circuit, ValidationContext& context );
    };
} // namespace sw
