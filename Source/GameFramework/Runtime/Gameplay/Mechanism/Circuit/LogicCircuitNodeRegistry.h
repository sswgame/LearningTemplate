/**
 * @file LogicCircuitNodeRegistry.h
 * @brief 장치 노드 종류 레지스트리입니다. 종류 이름으로 입력과 출력 포트, 매개변수 테이블, 상태 크기, 스텝 함수를 찾습니다.
 * @details 회로 데이터는 종류를 이름으로 고른다. 코드에는 이 레지스트리(이름 붙은 연산의 테이블)만 있고, 새 센서, 연산자, 액추에이터는 종류 하나를
 *          등록하면 데이터에서 쓸 수 있다. 포트 값은 모두 참과 거짓의 수준(level)이고, "On…" 출력은 한 스텝 동안만 참인 펄스이다. 노드의 상태는 고정 크기의
 *          실수와 정수 슬롯뿐이므로, 회로 전체 상태를 바이트로 저장하고 해시하고 되감을 수 있다(`LogicCircuit`).
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Foundation/expected.h"
#include "Core/Math/Math.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/NameHashIndex.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Reflection/ReflectionMacros.h"

#include "GameFramework/GameFrameworkExports.h"

namespace sw
{
    /** @brief 노드가 회로에서 맡는 역할입니다. 센서는 바깥(씬이나 테스트)이 값을 넣고, 액추에이터는 바깥이 상태를 읽어서 오브젝트에 적용합니다. */
    ENUM()
    enum class LogicCircuitNodeCategory : uint8
    {
        Sensor   ENUMERATOR( Color = "Graph.Sensor" ) = 0,
        Operator ENUMERATOR( Color = "Graph.Operator" ),
        Actuator ENUMERATOR( Color = "Graph.Actuator" )
    };

    /** @brief 매개변수 값의 형식입니다. */
    enum class LogicCircuitParamKind : uint8
    {
        Number = 0, ///< 실수 하나
        Vector,     ///< 실수 1..4 개("0 3 0")
        Text        ///< 문자열 그대로(이름, 경로, 목록). 종류의 초기화가 해석한다
    };

    /** @brief 매개변수 하나의 이름, 형식, 기본값입니다. */
    struct LogicCircuitParamInfo
    {
        hashed_string         _name{};
        string                _defaultText{};
        LogicCircuitParamKind _type{ LogicCircuitParamKind::Number };
    };
} // namespace sw

namespace sw
{
    /** @brief 노드 하나의 매개변수를 해석한 값입니다. 인덱스는 종류의 매개변수 테이블 순서와 같습니다. */
    struct LogicCircuitParamValue
    {
        float4 _vector{};
        string _text{};
    };
} // namespace sw

namespace sw
{
    /**
     * @struct LogicCircuitNodeContext
     * @brief 스텝 함수와 초기화 함수가 받는 노드 한 개의 뷰입니다. 상태 슬롯은 회로의 저장 대상이고, 나머지는 이번 스텝의 입력입니다.
     */
    struct SW_GF_API LogicCircuitNodeContext
    {
        const LogicCircuitParamValue* _pParam{ nullptr };
        float32*                      _pFloatState{ nullptr };
        int32*                        _pIntState{ nullptr };
        string*                       _pError{ nullptr };     ///< 초기화에서만 쓴다. 매개변수가 틀렸으면 이유를 적는다
        float32                       _sensorValue{ 0.0f };   ///< 센서의 현재 수준(인원, 무게, 거리)
        float32                       _sensorImpulse{ 0.0f }; ///< 지난 스텝 뒤로 쌓인 충격(피해, 사용 횟수). 이번 스텝이 소비한다
        float32                       _pathLength{ 0.0f };    ///< 무버가 따라갈 경로의 길이. 바깥이 지정하며, 0 이면 매개변수 `length` 를 쓴다
        float32                       _stepTime{ 0.0f };
        uint32                        _stepIndex{ 0 };
        uint32                        _inputBits{ 0 };
        uint32                        _previousInputBits{ 0 };
        uint32                        _connectedInputBits{ 0 };
        uint32                        _outputBits{ 0 }; ///< 들어올 때는 지난 스텝의 출력이고, 나갈 때는 이번 스텝의 출력이다

        bool isInput( uint32 port ) const { return ( _inputBits & ( 1u << port ) ) != 0; }
        bool wasInput( uint32 port ) const { return ( _previousInputBits & ( 1u << port ) ) != 0; }
        bool isConnected( uint32 port ) const { return ( _connectedInputBits & ( 1u << port ) ) != 0; }
        bool isRising( uint32 port ) const { return isInput( port ) && wasInput( port ) == false; }
        bool wasOutput( uint32 port ) const { return ( _outputBits & ( 1u << port ) ) != 0; }
        /** @brief 연결됐으면 그 수준이고, 아니면 @p bUnconnected 입니다. 자동 시작이나 처음부터 켜짐 같은 매개변수가 기본값을 정합니다. */
        bool          isInputHigh( uint32 port, bool bUnconnected ) const { return isConnected( port ) ? isInput( port ) : bUnconnected; }
        float32       getNumber( uint32 param ) const { return _pParam[param]._vector._x; }
        float3        getVector( uint32 param ) const { return float3{ _pParam[param]._vector._x, _pParam[param]._vector._y, _pParam[param]._vector._z }; }
        const string& getText( uint32 param ) const { return _pParam[param]._text; }
        /** @brief 초를 스텝 수로 바꿉니다. 반올림하며 최소 @p minSteps 입니다. 시간 규칙은 모두 스텝 수로 세므로 누적 오차가 없습니다. */
        int32 toSteps( float32 seconds, int32 minSteps ) const;
        /** @brief 출력 비트 하나를 켜거나 끕니다. */
        void setOutput( uint32 port, bool bValue );
    };
} // namespace sw

namespace sw
{
    /** @brief 노드 종류 하나입니다. */
    struct SW_GF_API LogicCircuitNodeKind
    {
        using InitializeFunc = bool ( * )( LogicCircuitNodeContext& context );
        using StepFunc       = void ( * )( LogicCircuitNodeContext& context );

        hashed_string                 _name{};
        vector<hashed_string>         _listInput{};  ///< 입력 포트 이름(포트 번호는 인덱스와 같음, 최대 32)
        vector<hashed_string>         _listOutput{}; ///< 출력 포트 이름(포트 번호는 인덱스와 같음, 최대 32)
        vector<LogicCircuitParamInfo> _listParam{};
        InitializeFunc                _pInitialize{ nullptr }; ///< 처음 상태를 매개변수로 채운다. 매개변수가 틀렸으면 `_pError` 에 이유를 적고 false 를 반환한다
        StepFunc                      _pStep{ nullptr };
        /**
         * @brief 고리를 끊는 노드(지연)만 씁니다. 스텝이 끝날 때 이번 스텝의 입력을 받아 둡니다. 이 노드의 스텝 함수는 입력을 보지 않고 저장된 값으로
         *        출력을 내므로 다른 노드보다 먼저 실행됩니다. 이 노드로 들어가는 배선은 평가 순서를 제약하지 않으므로, 이 노드를 지나는 고리는 허용됩니다.
         */
        StepFunc _pCommit{ nullptr };
        uint16   _floatStateCount{ 0 }; ///< 실수 상태 슬롯 수. `LogicCircuitNodeState::kMaxSlotCount` 이하(`registerKind` 가 막는다)
        uint16   _intStateCount{ 0 };   ///< 정수 상태 슬롯 수. 같은 상한이다
        /**
         * @brief 상태 슬롯의 뜻 버전입니다. 슬롯의 배치나 뜻을 바꾸면 올립니다.
         * @details 저장된 상태(`LogicCircuitNodeState::_stateVersion`)와 다르면 그 노드의 상태는 읽지 않고 컴포넌트가 오류로 멈춘다(`LogicCircuitStateMatch::Mismatch`).
         *          슬롯 수만 대조하면 같은 수 안에서 뜻이 바뀐 변경(슬롯 둘의 순서를 바꿈)을 잡지 못한다.
         */
        uint16                   _stateVersion{ 0 };
        LogicCircuitNodeCategory _category{ LogicCircuitNodeCategory::Operator };

        /** @brief 이름의 입력 포트 번호입니다. 없으면 비어 있습니다. */
        optional<uint32> findInput( const hashed_string& name ) const;
        /** @brief 이름의 출력 포트 번호입니다. 없으면 비어 있습니다. */
        optional<uint32> findOutput( const hashed_string& name ) const;
        /** @brief 이름의 매개변수 번호입니다. 없으면 비어 있습니다. */
        optional<uint32> findParam( const hashed_string& name ) const;
        bool             canBreakCycle() const { return _pCommit != nullptr; }
    };
} // namespace sw

namespace sw
{
    /**
     * @class LogicCircuitNodeRegistry
     * @brief 종류 이름으로 정의를 찾는 레지스트리입니다. 내장 종류(센서, 연산자, 액추에이터)를 모두 가진 기본 레지스트리는 `LogicCircuitNodeRegistrySubsystem` 가 가진다.
     *        게임은 그것을 복사해서 종류를 추가한 레지스트리로 회로를 만들 수 있습니다.
     */
    REFLECT()
    class SW_GF_API LogicCircuitNodeRegistry
    {
    public:
        REFLECT_BODY();

        /** @brief 종류를 추가합니다. 이름이 이미 있거나, 이름의 32 비트 해시가 다른 종류와 같거나(오류 로그), 포트가 32 개를 넘거나, 상태 슬롯이 `LogicCircuitNodeState::kMaxSlotCount` 를 넘으면 false 입니다. */
        [[nodiscard]] bool registerKind( const LogicCircuitNodeKind& kind );
        /** @brief 이름에 해당하는 종류입니다. 없으면 nullptr 입니다. */
        const LogicCircuitNodeKind*         findKind( const hashed_string& name ) const;
        const vector<LogicCircuitNodeKind>& getKinds() const { return _registry.getItems(); }

        /** @brief 내장 종류를 @p inoutRegistry 에 추가합니다. `LogicCircuitNodeRegistrySubsystem` 가 씁니다. */
        static void registerBuiltinKinds( LogicCircuitNodeRegistry& inoutRegistry );

    private:
        /**
         * @brief 내장 `Mover` 종류의 `mode` 매개변수입니다. 데이터는 열거자 이름(`Once` · `Loop` · `PingPong`)으로 적는다.
         * @details 내장 Mover 만 쓰므로 private 중첩이다 — 이름 표는 리플렉션(`ENUM`)이 내고, 등록기는 위 `REFLECT_BODY()` friend 로 닿는다. 짧은 이름은 레지스트리 전역에서 하나여야 해서 주인 이름(`InterpToMovement`)을 붙인다.
         */
        ENUM()
        enum class InterpToMovementMode : int32
        {
            Once = 0,
            Loop,
            PingPong
        };

        /** @brief 내장 Mover 의 초기화(`mode` · `curve` 읽기)입니다. 모르는 이름이면 이유를 적고 false 입니다. */
        [[nodiscard]] static bool initializeMover( LogicCircuitNodeContext& context );
        /** @brief 내장 Mover 의 스텝입니다(`registerBuiltinKinds` 의 Mover 설명 참고). */
        static void stepMover( LogicCircuitNodeContext& context );

        NameRegistry<LogicCircuitNodeKind> _registry{};
        /// @brief 종류 이름의 32 비트 해시 색인입니다. 회로 상태가 종류를 그 해시로 적어(`LogicCircuitNodeState::_kind`) 같은 해시의 두 종류를 가리지 못한다 — 공용 충돌 검사 색인으로 등록에서 막는다.
        NameHashIndex<uint32> _kindHashIndex{};
    };
} // namespace sw

namespace sw
{
    /**
     * @class LogicCircuitNodeRegistrySubsystem
     * @brief 내장 종류를 모두 가진 기본 레지스트리를 가진 GameFramework 의 모듈 서브시스템입니다(`game::getSubsystem<LogicCircuitNodeRegistrySubsystem>()`).
     * @details 엔진 범위 아래 GameFramework 의 자식 범위에 선다(`SW_MODULE_SUBSYSTEM( Engine, Process, … )` — 언리얼 `UEngineSubsystem`). 기동이 내장 종류를 채우고 그 뒤로 바꾸지 않는다.
     *          예전에는 소유자 없는 엔진 수명 값(`ScopeOwned`)을 정적 함수가 처음 부를 때 만들었다 — 이제 수명과 초기화 시점을 범위가 정한다.
     */
    class SW_GF_API LogicCircuitNodeRegistrySubsystem final : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다. */
        static constexpr const utf8* kSubsystemName = "LogicCircuitNodeKinds";

        SubsystemInitResult initializeSubsystem() override;
        void                shutdownSubsystem() override;
        const utf8*         getSubsystemName() const override { return kSubsystemName; }

        /** @brief 내장 종류를 모두 가진 레지스트리입니다. */
        const LogicCircuitNodeRegistry& getRegistry() const { return _registry; }

    private:
        LogicCircuitNodeRegistry _registry{}; ///< 기동이 내장 종류로 채운다
    };
} // namespace sw
