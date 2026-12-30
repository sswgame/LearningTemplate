/**
 * @file GimmickNodeRegistry.h
 * @brief 장치 노드 종류 레지스트리입니다. 종류 이름으로 입력과 출력 포트, 매개변수 테이블, 상태 크기, 스텝 함수를 찾습니다.
 * @details 회로 데이터는 종류를 이름으로 고른다. 코드에는 이 레지스트리(이름 붙은 연산의 테이블)만 있고, 새 트리거, 연산자, 액추에이터는
 *          `GimmickNodeRegistry.cpp` 에 종류 구조체와 등록 줄 하나를 두면 데이터에서 쓸 수 있다. 포트 값은 모두 참과 거짓의 수준(level)이고, "On…" 출력은 한 스텝 동안만 참인 펄스이다. 노드의 상태는 고정 크기의
 *          실수와 정수 슬롯뿐이므로, 회로 전체 상태를 바이트로 저장하고 해시하고 되감을 수 있다(`Gimmick`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/NameHashCollisionMap.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/Subsystem.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Gameplay/Behavior/FlagName.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;
    class GimmickComponent;
    class GimmickTriggerComponent;
    struct AssetTypeDesc;
    struct GimmickActuatorContext; // `GimmickSceneOps.h`
    struct GimmickTriggerContext;

    /** @brief 노드가 회로에서 맡는 역할입니다. 트리거는 바깥(씬이나 테스트)이 값을 넣고, 액추에이터는 바깥이 상태를 읽어서 오브젝트에 적용합니다. */
    ENUM()
    enum class GimmickNodeCategory : uint8
    {
        Trigger  ENUMERATOR( Color = "Graph.Trigger" ) = 0,
        Operator ENUMERATOR( Color = "Graph.Operator" ),
        Actuator ENUMERATOR( Color = "Graph.Actuator" ),
    };

    /** @brief 매개변수 값의 형식입니다. */
    ENUM()
    enum class GimmickParamType : uint8
    {
        Number = 0, ///< 실수 하나
        Vector,     ///< 실수 1..4 개("0 3 0")
        Text,       ///< 문자열 그대로(이름, 목록). 종류의 초기화가 해석한다. 에셋은 `Asset` 이다
        Flag,       ///< 플래그 표에 선언된 게임 플래그 이름(`FlagName`). 회로를 읽을 때 표와 대조한다(비면 빈 플래그)
        Asset,      ///< 에셋 참조(`guid:<32자>` 나 경로). 회로를 읽을 때 지금 경로로 풀고 대상 종류를 본다(비면 가리키지 않음)
    };

    /** @brief 매개변수 하나의 이름, 형식, 기본값입니다. */
    struct GimmickParamInfo
    {
        hashed_string        _name{};
        string               _defaultText{};
        const AssetTypeDesc* _pAssetType{ nullptr }; ///< `GimmickParamType::Asset` 이 가리키는 에셋 종류. 다른 형식이면 nullptr 이다
        GimmickParamType     _type{ GimmickParamType::Number };
    };

    /** @brief 노드 하나의 매개변수를 해석한 값입니다. 인덱스는 종류의 매개변수 테이블 순서와 같습니다. */
    struct GimmickParamValue
    {
        float4   _vector{};
        string   _text{};  ///< `GimmickParamType::Asset` 은 비운다(적힌 글이 `guid:` 라 경로로 쓰지 못한다)
        FlagName _flag{};  ///< `GimmickParamType::Flag` 만 채운다
        AssetID  _asset{}; ///< `GimmickParamType::Asset` 만 채운다
    };

    /**
     * @struct GimmickNodeContext
     * @brief 스텝 함수와 초기화 함수가 받는 노드 한 개의 뷰입니다. 상태 슬롯은 회로의 저장 대상이고, 나머지는 이번 스텝의 입력입니다.
     */
    REFLECT( DevReflect )
    struct SW_GAME_API GimmickNodeContext
    {
        REFLECT_BODY( DevReflect );
        const GimmickParamValue* _pParam{ nullptr };
        float32*                 _pFloatState{ nullptr };
        int32*                   _pIntState{ nullptr };
        string*                  _pError{ nullptr };      ///< 초기화에서만 쓴다. 매개변수가 틀렸으면 이유를 적는다
        float32                  _triggerValue{ 0.0f };   ///< 트리거의 현재 수준(인원, 무게, 거리)
        float32                  _triggerImpulse{ 0.0f }; ///< 지난 스텝 뒤로 쌓인 충격(피해, 사용 횟수). 이번 스텝이 소비한다
        float32                  _pathLength{ 0.0f };     ///< 무버가 따라갈 경로의 길이. 바깥이 지정하며, 0 이면 매개변수 `length` 를 쓴다
        float32                  _stepTime{ 0.0f };
        uint32                   _stepIndex{ 0 };
        uint32                   _inputBits{ 0 };
        uint32                   _previousInputBits{ 0 };
        uint32                   _connectedInputBits{ 0 };
        uint32                   _outputBits{ 0 }; ///< 들어올 때는 지난 스텝의 출력이고, 나갈 때는 이번 스텝의 출력이다

        bool isInput( uint32 port ) const { return ( _inputBits & ( 1u << port ) ) != 0; }
        bool isRising( uint32 port ) const { return isInput( port ) && wasInput( port ) == false; }
        bool wasOutput( uint32 port ) const { return ( _outputBits & ( 1u << port ) ) != 0; }
        /** @brief 연결됐으면 그 수준이고, 아니면 @p bUnconnected 입니다. 자동 시작이나 처음부터 켜짐 같은 매개변수가 기본값을 정합니다. */
        bool            isInputHigh( uint32 port, bool bUnconnected ) const { return isConnected( port ) ? isInput( port ) : bUnconnected; }
        float32         getNumber( uint32 param ) const { return _pParam[param]._vector._x; }
        const string&   getText( uint32 param ) const { return _pParam[param]._text; }
        const FlagName& getFlag( uint32 param ) const { return _pParam[param]._flag; }
        /** @brief 초를 스텝 수로 바꿉니다. 반올림하며 최소 @p minSteps 입니다. 시간 규칙은 모두 스텝 수로 세므로 누적 오차가 없습니다. */
        int32 toSteps( float32 seconds, int32 minSteps ) const;
        /** @brief 출력 비트 하나를 켜거나 끕니다. */
        void setOutput( uint32 port, bool bValue );

    private:
        bool isConnected( uint32 port ) const { return ( _connectedInputBits & ( 1u << port ) ) != 0; }
        FUNCTION( TestCallable )
        bool wasInput( uint32 port ) const { return ( _previousInputBits & ( 1u << port ) ) != 0; }
    };

    /**
     * @struct GimmickSceneBinding
     * @brief 노드 종류가 씬에서 하는 일입니다. 트리거로서 대상에서 무엇을 읽고 액추에이터로서 무엇을 적용하는지 적습니다. 논리 노드는 모두 비어 있습니다.
     * @details 종류 정의(`GimmickNodeType::_scene`)가 갖는다 — 종류 이름을 두 곳에 적지 않는다. 내장 종류의 함수는 `GimmickSceneOps` 다. 함수는 `GimmickComponent` 가 부른다.
     */
    struct GimmickSceneBinding
    {
        /** @brief 바인딩 하나가 읽는 매개변수 수의 상한입니다. */
        static constexpr uint32 kMaxParam = 2;

        /** @brief 노드의 대상에 있어야 하는 것입니다. 뒤 값은 앞 값을 포함한다. */
        ENUM()
        enum class TargetNeed : uint8
        {
            Nothing = 0,
            Trigger,       ///< `GimmickTriggerComponent`
            OverlapSensor, ///< 트리거와 겹침 감지체(겹친 것을 읽는다)
        };

        using BindFunction          = bool ( * )( GimmickComponent& self, int32 node, const GameObject* pTarget );
        using ReadFunction          = void ( * )( GimmickComponent& self, const GimmickTriggerContext& context );
        using ApplyFunction         = void ( * )( GimmickComponent& self, const GimmickActuatorContext& context );
        using OffTickSampleFunction = float32 ( * )( const GimmickTriggerComponent& trigger );

        const utf8*           _arrParamName[kMaxParam]{}; ///< 함수가 읽는 매개변수 이름(빈 칸은 nullptr). 함수의 칸 순서다. 종류가 선언하지 않은 이름이면 `linkParams` 가 회로를 멈춘다
        const utf8*           _pOutput{ nullptr };        ///< 작동기가 읽는 출력 이름(없으면 nullptr)
        bool                  _bPulse{ false };           ///< 출력이 켜진 스텝마다 한 번씩 도는 펄스 작동기(`recordPulse`). 아니면 틱의 마지막 값만 적용한다
        TargetNeed            _targetNeed{ TargetNeed::Nothing };
        BindFunction          _pBind{ nullptr };           ///< 노드를 묶을 때 한 번 부른다(대상이 없으면 nullptr 을 받는다). false 면 그 노드를 묶지 않는다
        OffTickSampleFunction _pSampleOffTick{ nullptr };  ///< 틱 밖에서 받아 두는 값(`_listPlateWeight`). 남의 컴포넌트를 읽어 틱의 스텝이 바로 부를 수 없는 것
        ReadFunction          _pRead{ nullptr };           ///< 트리거: 스텝마다 대상에서 읽어 회로에 넣는다
        ApplyFunction         _pApply{ nullptr };          ///< 액추에이터: 회로 값을 대상에 적용한다
        const utf8*           _pWorldFlagParam{ nullptr }; ///< 출력 0 을 월드 플래그에 쓰는 종류의 플래그 매개변수 이름(`GimmickFlagBinding::collect`)

        /** @brief 컴포넌트가 부를 함수가 하나도 없으면 true 입니다(월드 플래그는 `GimmickFlagBinding` 이 따로 묶는다). */
        bool isEmpty() const { return _pBind == nullptr && _pRead == nullptr && _pApply == nullptr; }
    };

    /** @brief 노드 종류 하나입니다. */
    struct SW_GAME_API GimmickNodeType
    {
        using InitializeFunction = bool ( * )( GimmickNodeContext& context );
        using StepFunction       = void ( * )( GimmickNodeContext& context );
        using StateRangeFunction = bool ( * )( const int32* pIntState );

        hashed_string            _name{};
        vector<hashed_string>    _listInput{};  ///< 입력 포트 이름(포트 번호는 인덱스와 같음, 최대 32)
        vector<hashed_string>    _listOutput{}; ///< 출력 포트 이름(포트 번호는 인덱스와 같음, 최대 32)
        vector<GimmickParamInfo> _listParam{};
        InitializeFunction       _pInitialize{ nullptr }; ///< 처음 상태를 매개변수로 채운다. 매개변수가 틀렸으면 `_pError` 에 이유를 적고 false 를 반환한다
        StepFunction             _pStep{ nullptr };
        /**
         * @brief 고리를 끊는 노드(지연)만 씁니다. 스텝이 끝날 때 이번 스텝의 입력을 받아 둡니다. 이 노드의 스텝 함수는 입력을 보지 않고 저장된 값으로
         *        출력을 내므로 다른 노드보다 먼저 실행됩니다. 이 노드로 들어가는 배선은 평가 순서를 제약하지 않으므로, 이 노드를 지나는 고리는 허용됩니다.
         */
        StepFunction _pCommit{ nullptr };
        /**
         * @brief 정수 슬롯 값이 스텝 함수가 배열 인덱스 · 비트 시프트 · 열거형으로 쓰는 범위 안인지 봅니다. 그렇게 쓰는 슬롯이 없는 종류는 비워 둡니다.
         * @details 세이브 · 넷 스냅숏의 슬롯은 바깥 입력이라 `Gimmick::loadState` 가 옮기기 전에 부르고, 범위 밖이면 거절한다. 스텝 함수가 잘라 쓰면 깨진 상태로 계속 돈다.
         */
        StateRangeFunction _pIsStateInRange{ nullptr };
        uint16             _floatStateCount{ 0 }; ///< 실수 상태 슬롯 수. `GimmickNodeState::kMaxSlotCount` 이하(`registerType` 가 막는다)
        uint16             _intStateCount{ 0 };   ///< 정수 상태 슬롯 수. 같은 상한이다
        /**
         * @brief 상태 슬롯의 뜻 버전입니다. 슬롯의 배치나 뜻을 바꾸면 올립니다.
         * @details 저장된 상태(`GimmickNodeState::_stateVersion`)와 다르면 그 노드의 상태는 읽지 않고 컴포넌트가 오류로 멈춘다(`GimmickStateMatch::Mismatch`).
         *          슬롯 수만 대조하면 같은 수 안에서 뜻이 바뀐 변경(슬롯 둘의 순서를 바꿈)을 잡지 못한다.
         */
        uint16              _stateVersion{ 0 };
        GimmickNodeCategory _category{ GimmickNodeCategory::Operator };
        GimmickSceneBinding _scene{};

        /** @brief 컴포넌트가 씬에서 할 일이 있으면 그 바인딩이고, 없으면 nullptr 입니다. */
        const GimmickSceneBinding* findScene() const { return _scene.isEmpty() ? nullptr : &_scene; }

        /** @brief 이름의 입력 포트 번호입니다. 없으면 비어 있습니다. */
        optional<uint32> findInput( const hashed_string& name ) const;
        /** @brief 이름의 출력 포트 번호입니다. 없으면 비어 있습니다. */
        optional<uint32> findOutput( const hashed_string& name ) const;
        /** @brief 이름의 매개변수 번호입니다. 없으면 비어 있습니다. */
        optional<uint32> findParam( const hashed_string& name ) const;
        bool             canBreakCycle() const { return _pCommit != nullptr; }
    };

    /**
     * @class GimmickNodeRegistry
     * @brief 종류 이름으로 정의를 찾는 레지스트리입니다. 내장 종류(트리거, 연산자, 액추에이터)를 모두 가진 기본 레지스트리는 `GimmickNodeRegistrySubsystem` 가 가진다
     *        (목록이 종류를 소유해 복사하지 않는다).
     */
    REFLECT()
    class SW_GAME_API GimmickNodeRegistry
    {
    public:
        REFLECT_BODY();

        GimmickNodeRegistry();
        GimmickNodeRegistry( const GimmickNodeRegistry& )            = delete;
        GimmickNodeRegistry& operator=( const GimmickNodeRegistry& ) = delete;

        /** @brief 종류를 모두 뺍니다(서브시스템이 다시 세울 때). */
        void clear();
        /** @brief 이름에 해당하는 종류입니다. 없으면 nullptr 입니다. */
        const GimmickNodeType*          findType( const hashed_string& name ) const;
        const vector<GimmickNodeType*>& getTypes() const { return _registry.getItems(); }

        /** @brief 내장 종류(`GimmickNodeRegistry.cpp` 의 등록 줄)를 모두 @p inoutRegistry 에 추가합니다. `GimmickNodeRegistrySubsystem` 가 씁니다. */
        static void registerBuiltinTypes( GimmickNodeRegistry& inoutRegistry );

    private:
        /** @brief 종류를 추가합니다. 이름이 이미 있거나, 이름의 32 비트 해시가 다른 종류와 같거나(오류 로그), 포트가 32 개를 넘거나, 상태 슬롯이 `GimmickNodeState::kMaxSlotCount` 를 넘거나, 에셋 매개변수가 대상 종류를 선언하지 않았으면 false 입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        bool registerType( const GimmickNodeType& type );

    private:
        RegistrationList<GimmickNodeType> _registry; ///< 종류 이름 → 정의(목록이 소유, 대소문자 무시)
        /// @brief 종류 이름의 32 비트 해시 색인입니다. 회로 상태가 종류를 그 해시로 적어(`GimmickNodeState::_type`) 같은 해시의 두 종류를 가리지 못한다 — 공용 충돌 검사 map 으로 등록에서 막는다.
        NameHashCollisionMap<uint32> _mapTypeName;
    };

    /**
     * @class GimmickNodeRegistrySubsystem
     * @brief 내장 종류를 모두 가진 기본 레지스트리를 가진 GameFramework 의 모듈 서브시스템입니다(`GameInstanceSubsystem::getSubsystem<GimmickNodeRegistrySubsystem>()`).
     * @details 엔진 범위 아래 GameFramework 의 자식 범위에 선다(`SW_MODULE_SUBSYSTEM( Engine, … )` — 언리얼 `UEngineSubsystem`). 기동이 내장 종류를 채우고 그 뒤로 바꾸지 않는다.
     *          수명과 초기화 시점은 범위가 정한다(처음 부를 때 만드는 정적 값이 아니다).
     */
    class SW_GAME_API GimmickNodeRegistrySubsystem final : public Subsystem
    {
    public:
        /** @brief 서브시스템 이름입니다. */
        SW_SUBSYSTEM_NAME( "GimmickNodeTypes", MemoryTag::Game );

        SubsystemInitResult initializeSubsystem() override;
        void                shutdownSubsystem() override;

        /** @brief 내장 종류를 모두 가진 레지스트리입니다. */
        const GimmickNodeRegistry& getRegistry() const { return _registry; }

    private:
        GimmickNodeRegistry _registry{}; ///< 기동이 내장 종류로 채운다
    };
} // namespace sw
