/**
 * @file RigNode.h
 * @brief 후처리 리그의 노드 기반입니다. 대상(본, 소켓, 오브젝트) 서술, 노드가 받는 컨텍스트(준비, 평가, 바인딩), 노드 기반 클래스, 노드 종류의 등록 줄(`RigNodeEntry`)을 담습니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Animation/Rig/RigNodeParams.h"
#include "Engine/Animation/Scene/AnimationLODState.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Base/EngineConstants.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    struct RigSolveSpace;

    class RigInstance;
    class RigPoseBuffer;
    class Skeleton;
    class ValidationContext;

    /** @brief 대상이 무엇을 따르는가입니다. */
    ENUM()
    enum class RigTargetType : uint8
    {
        Bone = 0, ///< 본이다. 자기 유닛이면 현재 작업 포즈를, 다른 유닛이면 그 유닛의 이번 프레임 포즈를 쓴다.
        Socket,   ///< 소켓(부모 본 + 로컬 변환)이다. 자기 유닛이면 본과 같고, 다른 유닛이면 그 유닛의 소켓 테이블로 찾는다.
        Object,   ///< 다른 GameObject 의 월드 변환이다(게임 스레드에서 프레임 시작에 기록한다).
        Trace,    ///< 접촉점이다. 준비 단계가 자기 본(`trace_from`)에서 광선을 쏘아 닿은 면(+ 법선 × `surface_offset`)이 대상이다(손을 벽 · 난간에).
        Point,    ///< 호스트가 넣는 월드 점이다(`PoseModifierComponent::setTargetPoint` — 게임 규칙이 아는 손 · 발 자리). 켜고 끌 때 `blend_speed` 로 섞는다.
    };

    /**
     * @brief 리그 데이터의 대상 하나입니다. 노드는 대상을 이름으로 가리킵니다.
     * @details `_skeletalMesh` 이 있으면 다른 유닛(장비 부품, 다른 캐릭터)의 본이나 소켓이며, 그 유닛이 먼저 평가되도록 의존을 건다(고리면 로드 오류).
     *          `_space` 가 있으면 대상을 프레임 시작에 그 자기 본 기준으로 기록해 두었다가 이번 포즈의 그 본에 다시 적용한다.
     *          무기처럼 손에 붙어 따라오는 것이 한 프레임 늦지 않게 따라가고, 무기 유닛에 의존을 걸지 않는다(손, 무기, 손 순환을 피한다).
     *          PROPERTY 칸은 `<targets><item …/>` 의 키다. 놓는 변환 · 광선 칸은 `RigTargetParams` 가 더한다(`RigAsset::addTarget` 이 옮긴다).
     */
    REFLECT()
    struct SW_API RigTargetDef
    {
        REFLECT_BODY();
        /**
         * @brief 접촉 대상(`RigTargetType::Trace`)의 광선입니다. 방향은 유닛 모델 공간이고, 닿지 않으면 가중치가 `blend_speed`(초당) 로 0 까지 내려간다.
         * @details 언리얼에서 Control Rig 트레이스로 IK 목표를 만드는 자리를 대상 하나로 둔다 — 어느 IK 노드든 같은 대상 이름으로 접촉점을 받는다.
         */
        struct TraceDef
        {
            float3  _direction{ 0.0f, 0.0f, 1.0f };
            float32 _distance{ 0.0f };
            float32 _surfaceOffset{ 0.0f };
            float32 _blendSpeed{ 0.0f }; ///< 0 이면 닿는 순간 1, 놓는 순간 0 이다.
        };

        PROPERTY( Name = "name", Required )
        hashed_string _name{};
        PROPERTY( Name = "bone" )
        hashed_string _bone{};
        PROPERTY( Name = "socket" )
        hashed_string _socket{};
        PROPERTY( Name = "object" )
        hashed_string _object{};
        PROPERTY( Name = "skeletalMesh" )
        hashed_string _skeletalMesh{};
        PROPERTY( Name = "space" )
        hashed_string _space{};
        PROPERTY( Name = "point" )
        bool          _bHostPoint{ false };
        RigTargetType _type{ RigTargetType::Bone };
        BoneTransform _offset{};
        TraceDef      _trace{}; ///< `RigTargetType::Trace` 의 광선(쏘는 본은 `_bone`). `_blendSpeed` 는 `Point` 도 쓴다

        /** @brief 다른 유닛 · 오브젝트를 따라가거나 호스트 점이라 호스트가 값을 넣어야 하는 대상인지 반환합니다. */
        bool isExternal() const { return _type == RigTargetType::Object || _type == RigTargetType::Point || _skeletalMesh.empty() == false; }
    };

    /**
     * @brief 대상(`<targets><item …/>`) 한 줄의 칸입니다. `RigTargetDef` 의 칸에 실행 값으로 바꿔 담을 칸(오일러 → 쿼터니언, 광선 방향 정규화)을 더한다.
     * @details `bone` · `socket` · `object` · `trace_from` · `point` 중 하나만 적는다(`RigAsset::addTarget` 이 본다).
     */
    REFLECT()
    struct SW_API RigTargetParams : public RigTargetDef
    {
        REFLECT_BODY();

        PROPERTY( Name = "translation", Units = m )
        float3 _translation{};
        PROPERTY( Name = "rotation" )
        EulerAngles _rotation{};
        PROPERTY( Name = "trace_from" )
        hashed_string _traceFrom{};
        PROPERTY( Name = "trace_direction" )
        float3 _traceDirection{};
        PROPERTY( Name = "trace_distance", Min = 0.0, Units = m )
        float32 _traceDistance{ 0.0f };
        PROPERTY( Name = "surface_offset", Units = m )
        float32 _surfaceOffset{ 0.0f };
        PROPERTY( Name = "blend_speed", Min = 0.0 )
        float32 _blendSpeed{ 0.0f };
    };

    /** @brief 발 디딤이 쓰는 땅 광선 질의입니다(게임 스레드). 물리 씬을 감싼 쪽이 구현합니다. */
    class IRigGroundQuery
    {
    public:
        /** @brief 땅 질의의 결과입니다(월드). 법선은 기본이 0 이다 — 채우지 않은 답을 평평한 땅으로 여기지 않고 리그가 오류로 버린다(`Rig.GroundNormalMissing`). */
        struct Hit
        {
            float3 _position{};
            float3 _normal{}; ///< 닿은 면의 바깥 법선(월드, 단위)
        };

        IRigGroundQuery()                                    = default;
        virtual ~IRigGroundQuery()                           = default;
        IRigGroundQuery( const IRigGroundQuery& )            = delete;
        IRigGroundQuery& operator=( const IRigGroundQuery& ) = delete;

        /** @brief 월드 광선을 쏘아 처음 닿은 땅입니다. 없으면 false 입니다. */
        virtual bool raycastGround( const float3& origin, const float3& direction, float32 maxDistance, Hit& outHit ) const = 0;
    };

    /** @brief 노드 가중치를 움직이는 클립 커브 값입니다(애니메이터가 구현). */
    class IRigCurveSource
    {
    public:
        IRigCurveSource()                                    = default;
        virtual ~IRigCurveSource()                           = default;
        IRigCurveSource( const IRigCurveSource& )            = delete;
        IRigCurveSource& operator=( const IRigCurveSource& ) = delete;

        /** @brief 이번 프레임의 커브 값입니다. 없는 커브는 0 입니다. */
        virtual float32 getCurveValue( const hashed_string& curveName ) const = 0;
    };

    /** @brief 게임 스레드 준비 단계의 문맥입니다(프레임 시작, 단계들 앞). */
    struct RigPrepareContext
    {
        float4x4               _worldFromModel{};
        const IRigGroundQuery* _pGroundQuery{ nullptr };
        float3                 _worldGravity{ 0.0f, -constant::physics::kDefaultGravity, 0.0f }; ///< 월드 중력이다. 호스트가 설정된 물리 중력을 넣는다(애니메이션 계층은 물리를 모른다).
        float32                _deltaSeconds{ 0.0f };
        /**
         * @brief 유닛의 LOD 판정입니다. 등급(`_lodGrade`)을 노드의 `max_lod` 와 견주고, 꺼지고 켜지는 노드는 `_nodeFade` 동안 가중치를 옮깁니다.
         * @details LOD 판정을 하지 않는 호스트(테스트, 서버)는 기본값(등급 0)을 두어 모든 노드를 켭니다.
         */
        AnimationLODState _lodState{};
    };

    /** @brief 워커 평가 단계의 문맥입니다. */
    struct RigEvaluateContext
    {
        RigPoseBuffer*       _pPose{ nullptr };
        RigInstance*         _pInstance{ nullptr };
        float4x4             _worldFromModel{};
        const RigSolveSpace* _pSpace{ nullptr };
        float3               _worldGravity{ 0.0f, -constant::physics::kDefaultGravity, 0.0f }; ///< 준비 단계가 받은 월드 중력이다.
        float32              _deltaSeconds{ 0.0f };                                            ///< 지난 평가 뒤 흐른 시간이다(LOD 로 건너뛴 프레임 포함).
        float32              _nodeWeight{ 1.0f };                                              ///< 현재 노드의 가중치다. 본이 아닌 출력(모프 가중치)에는 노드가 직접 곱한다.
        mutable float4x4     _modelFromWorld{};                                                ///< `getModelFromWorld` 의 캐시다. 직접 읽지 않는다.
        mutable bool         _bModelFromWorldReady{ false };                                   ///< 캐시를 풀었는지다.

        /** @brief `_worldFromModel` 의 역행렬입니다. 처음 부를 때 한 번 풀고 같은 평가 안의 다른 노드(스프링 사슬 여럿)가 나눠 씁니다. 부르는 노드가 없으면 풀지 않습니다. */
        const float4x4& getModelFromWorld() const
        {
            if ( _bModelFromWorldReady == false )
            {
                _modelFromWorld       = _worldFromModel.inverseAffine();
                _bModelFromWorldReady = true;
            }
            return _modelFromWorld;
        }
    };

    /** @brief 노드를 스켈레톤과 대상에 바인딩하는 컨텍스트입니다(게임 스레드에서 리그를 붙일 때 한 번 씁니다). */
    struct SW_API RigBindContext
    {
        const Skeleton* _pSkeleton{ nullptr };
        RigInstance*    _pInstance{ nullptr };
        string_view     _label{};

        /** @brief 본 번호입니다. 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool tryGetBone( const hashed_string& name, uint32& outBone ) const;
        /** @brief 대상 번호입니다. 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool tryGetTarget( const hashed_string& name, uint32& outTarget ) const;
        /** @brief 본 목록을 번호로 바꿉니다. @p bChain 이면 사슬의 각 본이 다음 본의 조상인지 검사합니다. */
        [[nodiscard]] bool tryGetBones( const vector<hashed_string>& listName, vector<uint32>& outListBone, bool bChain ) const;
    };

    /** @brief 출력 이름을 푼 자리입니다(`RigOutputPin::find`). */
    struct RigOutputPinRef
    {
        uint32 _pin{ 0 };     ///< 핀 표의 줄 번호
        uint32 _element{ 0 }; ///< 번호 핀의 원소 번호(번호 없는 핀은 0)
    };

    /**
     * @brief 노드 출력 핀 하나입니다. 노드 종류마다 정적 배열 하나로 두고, 이름 풀이는 `find` 한 곳이 한다(언리얼 애니메이션 노드의 출력 핀 표 자리).
     * @details `_bIndexed` 핀은 `<이름>_<번호>`(0 부터, 자릿수 제한 없음)로 목록 원소 하나를 가리킨다(발 디딤의 `foot_offset_<발>`).
     */
    struct RigOutputPin
    {
        string_view _name{};
        bool        _bIndexed{ false };

        /** @brief @p output 이 가리키는 핀과 원소입니다. 표에 없는 이름 · 번호가 아닌 꼬리면 값이 없다(원소 수 검사는 노드가 한다). */
        [[nodiscard]] SW_API static optional<RigOutputPinRef> find( span<const RigOutputPin> listPin, string_view output );
    };

    /**
     * @class RigNode
     * @brief 노드 하나입니다. 데이터(파라미터)와 실행 상태(스프링 입자, 부모 바꾸기 오프셋 등)를 함께 보관합니다. 에셋이 원형을 가지고 인스턴스가 복제합니다.
     * @details 가중치 = `_weight` × (커브가 있으면 그 값) × (시퀀서 슬롯이 있으면 그 값, 정하지 않았으면 1)이다. 가중치가 1 보다 작으면 노드가 쓴
     *          본(`collectWrittenBones`)의 로컬을 노드 앞의 값과 섞는다. 가중치가 0 이면 노드를 실행하지 않는다(상태도 멈춘다).
     *          유닛의 LOD 등급이 `max_lod` 보다 높으면 노드 가중치를 페이드로 0 까지 내려 끄고, 다 꺼지는 순간 `reset` 한다(다시 켜지면 애니메이션 포즈에서
     *          가중치 0 부터 오른다). 언리얼 애니메이션 노드의 LOD Threshold 에 해당한다 — 등급은 화면 크기(시야각 · 해상도와 무관)와 예산이 정하는 한 축이고
     *          (`AnimationLODState::_lodGrade`), 언리얼과 달리 경계에서 끊지 않고 잇는다.
     */
    class SW_API RigNode
    {
    public:
        RigNode();
        virtual ~RigNode()                   = default;
        RigNode( const RigNode& )            = default;
        RigNode& operator=( const RigNode& ) = default;

        /** @brief 같은 종류와 같은 파라미터의 새 노드를 만듭니다(상태는 초기화됩니다). */
        virtual unique_ptr<RigNode> clone() const = 0;
        /** @brief 종류 이름입니다 — 이 노드를 만든 등록 줄(`RigNodeEntry::createNode`)이 등록 이름을 적고 복제가 물려받는다. 노드마다 이름을 다시 적지 않는다(등록 이름과 어긋날 수 없다). */
        const hashed_string& getTypeName() const { return _typeName; }
        /** @brief 노드 원소 하나를 읽습니다. 노드는 자기 칸 구조체로 `readParams` 를 부르고, 칸 사이의 규칙만 더 본다. */
        [[nodiscard]] virtual bool parse( const XMLNode& element, ValidationContext& issues ) = 0;
        /** @brief 칸 사이의 규칙을 어긴 까닭을 @p issues 에 `Rig.Rig` 로 적고 false 를 돌려줍니다(`return failParse( … )`). */
        [[nodiscard]] static bool failParse( ValidationContext& issues, string_view message );
        /** @brief 이름을 번호로 바인딩합니다. 모르는 본이나 대상은 오류입니다. */
        [[nodiscard]] virtual bool bind( const RigBindContext& context ) = 0;
        /** @brief 게임 스레드 준비 단계입니다(땅 광선, 거리 LOD). */
        virtual void prepare( const RigPrepareContext& /*context*/ ) {}
        /** @brief 워커에서 포즈를 고칩니다. */
        virtual void evaluate( RigEvaluateContext& context ) = 0;
        /** @brief 쓰는 본을 모읍니다(가중치 섞기와 진단에 씁니다). 바인딩한 뒤에 호출합니다. */
        virtual void collectWrittenBones( vector<uint32>& inoutListBone ) const = 0;
        /** @brief 실행 상태를 버립니다(순간이동이나 다시 켤 때). */
        virtual void reset() {}
        /** @brief 월드 자리로 든 시뮬레이션 상태를 @p delta 만큼 옮깁니다(월드 원점 이동). */
        virtual void applyWorldOffset( const float3& /*delta*/ ) {}
        /** @brief 이름 붙은 조절 값을 받습니다(부모 바꾸기의 활성 부모 등). 모르는 조절이거나 값이 NaN · 무한대면 false 이고 상태는 그대로입니다. */
        bool setControl( const hashed_string& control, float32 value );
        /**
         * @brief 이름 붙은 출력 값을 읽습니다(마지막 평가의 상태 — 발 디딤의 골반 · 발 높이 등). 모르는 출력이면 false 입니다.
         * @details 시나리오 감시 · 진단이 게임 스레드에서 읽는다. 평가는 워커에서 돌므로 노드는 출력 값을 게임 스레드 준비 단계(`prepare`)에서 지난 평가의 상태로부터
         *          옮겨 두고 그 사본만 돌려준다 — 워커가 쓰는 칸을 게임 스레드가 직접 읽지 않는다. 이름은 노드의 핀 표(`getOutputPins`)로 푼다.
         */
        [[nodiscard]] bool tryGetOutputValue( const hashed_string& output, float32& outValue ) const;

        const hashed_string& getName() const { return _common._name; }
        float32              getWeight() const { return _common._weight; }
        /** @brief 기본 가중치를 바꿉니다(인스턴스의 복제본에만, 에디터 리그 패널과 런타임 조절이 씁니다). */
        void setWeight( float32 weight ) { _common._weight = weight; }
        /** @brief 노드를 켜 두는지입니다. 끄면 가중치가 0 인 것처럼 실행하지 않습니다(유니티 Animation Rigging 제약의 켜짐). */
        bool                 isEnabled() const { return _common._bEnabled; }
        void                 setEnabled( bool bEnabled ) { _common._bEnabled = bEnabled; }
        const hashed_string& getWeightCurve() const { return _common._weightCurve; }
        const hashed_string& getWeightSlot() const { return _common._weightSlot; }
        /** @brief 노드를 켜 두는 가장 높은 LOD 등급입니다. 비면 항상 켭니다. */
        optional<int32> getMaxLODGrade() const { return _common._maxLODGrade; }

    protected:
        /** @brief 원소를 칸 구조체 @p outParams(`RigNodeCommonParams` 를 물려받는다) 하나로 읽고 공통 키를 노드에 담습니다. @p pfnOtherSchema 는 `XMLFields::readProperties` 와 같다. */
        template <typename TParams>
        [[nodiscard]] bool readParams( const XMLNode& element, ValidationContext& issues, TParams& outParams, XMLFields::AcceptAttributeFunction pfnOtherSchema = nullptr )
        {
            auto [params, bRead] = XMLFields::readProperties<TParams>( element, issues, pfnOtherSchema );
            _common              = static_cast<const RigNodeCommonParams&>( params );
            outParams            = std::move( params );
            // 자식 원소 칸이 없는 노드는 칸 읽기가 자식을 보지 않는다 — 노드 원소는 어느 종류든 칸 아닌 자식을 받지 않는다.
            return XMLFields::hasOnlyFieldChildren<TParams>( element, issues ) && bRead;
        }
        /** @brief 한 원소에 칸 구조체 @p outParams 와 @p outExtra(물성 · 풀이처럼 노드들이 함께 쓰는 칸)의 칸이 같이 있는 노드를 읽습니다. 서로의 칸 이름을 넘기므로 어느 쪽에도 없는 이름만 모르는 키입니다. */
        template <typename TParams, typename TExtra>
        [[nodiscard]] bool readParams( const XMLNode& element, ValidationContext& issues, TParams& outParams, TExtra& outExtra )
        {
            const bool bParamsRead   = readParams( element, issues, outParams, &XMLFields::isFieldName<TExtra> );
            auto [extra, bExtraRead] = XMLFields::readProperties<TExtra>( element, issues, &XMLFields::isFieldName<TParams> );
            outExtra                 = std::move( extra );
            return bParamsRead && bExtraRead;
        }
        /** @brief 이 노드 종류의 출력 핀 표입니다. 출력이 없는 노드는 빈 표다. */
        virtual span<const RigOutputPin> getOutputPins() const { return {}; }
        /** @brief 푼 핀 @p ref 의 값입니다. 번호 핀의 원소가 범위 밖이면 false 입니다. */
        virtual bool readOutput( const RigOutputPinRef& /*ref*/, float32& /*outValue*/ ) const
        {
            return false;
        }
        /** @brief 노드가 받는 조절 값입니다. @p value 는 `setControl` 이 유한한 수만 넘긴다. 모르는 조절이면 false 입니다. */
        virtual bool applyControl( const hashed_string& /*control*/, float32 /*value*/ )
        {
            return false;
        }

    protected:
        RigNodeCommonParams _common; ///< 공통 키 · 기본값 · 범위(RigNodeParams.h)

    private:
        friend struct RigNodeEntry;

        hashed_string _typeName; ///< 등록 이름. 등록 줄만 적는다
    };

    /** @brief 노드 하나를 만드는 함수입니다. */
    using RigNodeFactory = unique_ptr<RigNode> ( * )();

    /**
     * @brief 노드 종류 하나의 등록 줄입니다. 데이터의 `type` 이 이름으로 고르고, 모르는 이름은 로드 오류입니다.
     * @details 노드를 정의한 .cpp 가 클래스 바로 뒤에 한 줄로 올린다 — 종류를 더할 때 고치는 곳은 그 .cpp 하나다(게임 · 키트도 같다).
     *          `SW_STATIC_REGISTRATION( rigNode, RigNodeEntry, RigNodeAutoRegister, Aim, "Aim", &RigNodeEntry::create<RigAimNode>, R"(<item … />)" );`
     */
    struct RigNodeEntry
    {
        static constexpr const utf8* kEntryType = "Rig node type";

        string_view    _name;
        RigNodeFactory _factory;
        /**
         * @brief 새 노드의 첫 데이터(틀)입니다. 종류가 요구하는 칸만 적은 `<item>` 원소이고, 비면 리그 창이 이 종류를 더하지 못한다.
         * @details 자리 표시는 `{bone}`(고른 본) · `{bone1}`(부모) · `{bone2}`(조부모) · `{bone3}` · `{target}` 이다. 사슬은 뿌리부터 적는다(노드가 조상 차례를 본다).
         *          필수 칸을 아는 곳은 노드의 `parse` 라 종류와 함께 등록한다(포즈 노드 종류의 `AnimationPoseNodeType::_fillDefault` 와 같은 자리). 어긋나면 `RigFileRewriteTest.EveryNodeTypeTemplateLoads` 가 진다.
         */
        string_view _newNodeXML{};

        /** @brief 등록 줄의 생성 함수입니다. @p kArgs 는 생성자에 넘긴다 — 한 노드 형식이 종류 여럿을 맡을 때(`create<RigChainIKNode, true>`). */
        template <typename TNode, auto... kArgs>
        static unique_ptr<RigNode> create()
        {
            return make_unique<TNode>( kArgs... );
        }

        string_view getEntryName() const { return _name; }
        bool        isEntryValid() const { return _factory != nullptr; }
        /** @brief 이 종류의 노드를 만들고 등록 이름을 적습니다. */
        SW_API unique_ptr<RigNode> createNode() const;
        /** @brief 등록 목록입니다. 이름은 대소문자를 보지 않고, 순서는 이름순이다(번역 단위의 초기화 순서와 무관하게 리그 창의 목록이 같다). */
        SW_API static LockedRegistrationList<const RigNodeEntry>& getEntries();
    };

    /** @brief 이름 → 노드 종류 표입니다(대소문자 무시). 리그를 읽는 작업자의 찾기와 모듈 로더의 등록이 겹치므로 목록이 잠금을 든다. */
    using RigNodeRegistry = NamedEntryRegistry<RigNodeEntry>;

    /** @brief 노드 종류의 정적 등록자입니다. */
    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( RigNodeAutoRegister, RigNodeEntry );
} // namespace sw
