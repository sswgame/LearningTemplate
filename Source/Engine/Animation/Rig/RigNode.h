/**
 * @file RigNode.h
 * @brief 후처리 리그의 노드 기반입니다. 대상(본, 소켓, 오브젝트) 서술, 노드가 받는 컨텍스트(준비, 평가, 바인딩), 엄격한 XML 읽기, 노드 기반 클래스를 담습니다.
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
#include "Core/Math/RigidTransform.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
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
    struct TypeInfo;
    enum class Requirement : uint8;

    /** @brief 대상이 무엇을 따르는가입니다. */
    ENUM()
    enum class RigTargetKind : uint8
    {
        Bone = 0, ///< 본이다. 자기 유닛이면 현재 작업 포즈를, 다른 유닛이면 그 유닛의 이번 프레임 포즈를 쓴다.
        Socket,   ///< 소켓(부모 본 + 로컬 변환)이다. 자기 유닛이면 본과 같고, 다른 유닛이면 그 유닛의 소켓 테이블로 찾는다.
        Object,   ///< 다른 GameObject 의 월드 변환이다(게임 스레드에서 프레임 시작에 기록한다).
        Trace,    ///< 접촉점이다. 준비 단계가 자기 본(`trace_from`)에서 광선을 쏘아 닿은 면(+ 법선 × `surface_offset`)이 대상이다(손을 벽 · 난간에).
        Point,    ///< 호스트가 넣는 월드 점이다(`PoseModifierComponent::setTargetPoint` — 게임 규칙이 아는 손 · 발 자리). 켜고 끌 때 `blend_speed` 로 섞는다.
    };

    /**
     * @brief 접촉 대상(`RigTargetKind::Trace`)의 광선입니다. 방향은 유닛 모델 공간이고, 닿지 않으면 가중치가 `blend_speed`(초당) 로 0 까지 내려간다.
     * @details 언리얼에서 Control Rig 트레이스로 IK 목표를 만드는 자리를 대상 하나로 둔다 — 어느 IK 노드든 같은 대상 이름으로 접촉점을 받는다.
     */
    struct RigTraceDef
    {
        float3  _direction{ 0.0f, 0.0f, 1.0f };
        float32 _distance{ 0.0f };
        float32 _surfaceOffset{ 0.0f };
        float32 _blendSpeed{ 0.0f }; ///< 0 이면 닿는 순간 1, 놓는 순간 0 이다.
    };

    /**
     * @brief 리그 데이터의 대상 하나입니다. 노드는 대상을 이름으로 가리킵니다.
     * @details `_skeletalMesh` 이 있으면 다른 유닛(장비 부품, 다른 캐릭터)의 본이나 소켓이며, 그 유닛이 먼저 평가되도록 의존을 건다(고리면 로드 오류).
     *          `_space` 가 있으면 대상을 프레임 시작에 그 자기 본 기준으로 기록해 두었다가 이번 포즈의 그 본에 다시 적용한다.
     *          무기처럼 손에 붙어 따라오는 것이 한 프레임 늦지 않게 따라가고, 무기 유닛에 의존을 걸지 않는다(손, 무기, 손 순환을 피한다).
     *          PROPERTY 칸은 `<targets><item …/>` 의 키다. 놓는 변환 · 광선 칸은 `RigTargetParams` 로 함께 읽어 옮긴다(`RigAsset::parseTarget`).
     */
    REFLECT()
    struct SW_API RigTargetDef
    {
        REFLECT_BODY();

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
        BoneTransform _offset{};
        RigTraceDef   _trace{}; ///< `RigTargetKind::Trace` 의 광선(쏘는 본은 `_bone`). `_blendSpeed` 는 `Point` 도 쓴다
        RigTargetKind _kind{ RigTargetKind::Bone };

        /** @brief 다른 유닛 · 오브젝트를 따라가거나 호스트 점이라 호스트가 값을 넣어야 하는 대상인지 반환합니다. */
        bool isExternal() const { return _kind == RigTargetKind::Object || _kind == RigTargetKind::Point || _skeletalMesh.empty() == false; }
    };
} // namespace sw

namespace sw
{
    /** @brief 호스트가 프레임마다 넣는 바깥 대상 값입니다(유닛 모델 공간). */
    struct RigTargetValue
    {
        RigidTransform   _pose{};
        optional<uint32> _relativeBone{}; ///< 있으면 `_pose` 가 이 본 기준의 상대 변환이며, 평가할 때 현재 그 본에 적용한다.
        float32          _weight{ 1.0f }; ///< IK 노드가 애니메이션 끝 본에서 대상으로 섞는 비율이다(`Point` 대상이 켜고 끌 때)
        uint8            _bValid{ SW_FALSE };
    };
} // namespace sw

namespace sw
{
    /** @brief 땅 질의의 결과입니다(월드). 법선은 기본이 0 이다 — 채우지 않은 답을 평평한 땅으로 여기지 않고 리그가 오류로 버린다(`Rig.GroundNormalMissing`). */
    struct RigGroundHit
    {
        float3 _position{};
        float3 _normal{}; ///< 닿은 면의 바깥 법선(월드, 단위)
    };
} // namespace sw

namespace sw
{
    /** @brief 발 디딤이 쓰는 땅 광선 질의입니다(게임 스레드). 물리 씬을 감싼 쪽이 구현합니다. */
    class IRigGroundQuery
    {
    public:
        IRigGroundQuery()                                    = default;
        virtual ~IRigGroundQuery()                           = default;
        IRigGroundQuery( const IRigGroundQuery& )            = delete;
        IRigGroundQuery& operator=( const IRigGroundQuery& ) = delete;

        /** @brief 월드 광선을 쏘아 처음 닿은 땅입니다. 없으면 false 입니다. */
        virtual bool raycastGround( const float3& origin, const float3& direction, float32 maxDistance, RigGroundHit& outHit ) const = 0;
    };
} // namespace sw

namespace sw
{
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
} // namespace sw

namespace sw
{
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
} // namespace sw

namespace sw
{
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
} // namespace sw

namespace sw
{
    /**
     * @class RigXMLList
     * @brief 목록 요소(`<bones>`, `<feet>` …)의 원소 `<item>` 들입니다. 원소는 번호로 꺼냅니다.
     */
    class SW_API RigXMLList
    {
    public:
        RigXMLList() = default;
        explicit RigXMLList( const XMLNode& listNode )
            : _listNode{ listNode }
        {
        }

        /** @brief 목록 요소가 있으면 true 입니다(목록을 적지 않은 선택 칸은 false). */
        bool isValid() const { return _listNode.isValid(); }
        /** @brief 원소(`<item>`) 수입니다. */
        size_t size() const;
        /** @brief @p index 번째 원소입니다. 범위 밖이면 무효 노드입니다. */
        XMLNode at( size_t index ) const;

    private:
        XMLNode _listNode;
    };
} // namespace sw

namespace sw
{
    /**
     * @class RigXMLReader
     * @brief 노드나 대상 요소 하나를 읽는 엄격한 리더입니다. 읽은 이름을 기록해 두고, `finish` 가 모르는 속성 · 자식을 오류로 냅니다.
     * @details 값은 속성이다(`bone="spine"`, `weight="0.5"`, 벡터는 `x,y,z`). 이름 목록과 객체 목록은 칸 이름의 자식 요소 안에 `<item>` 으로 늘어놓는다
     *          (`<bones><item>a</item><item>b</item></bones>`, `<feet><item root="…" mid="…" end="…" /></feet>`).
     *          모든 실패는 문서 읽기의 문맥(@p issues)에 `Rig.Rig` 로 적히고 리더는 실패 상태가 된다. 데이터가 조용히 기본값이 되지 않게 하려는 것이다.
     *          하위 요소의 리더도 같은 문맥을 받는다(`getIssues`). 로그는 문서를 읽은 쪽이 끝에서 한 번 낸다.
     */
    class SW_API RigXMLReader
    {
    public:
        RigXMLReader( const XMLNode& element, ValidationContext& issues );

        /**
         * @brief 속성 @p key 를 @p T 로 읽습니다(`XMLReadUtil::readAttribute` 가 받는 형식 · 문법). 키는 읽은 것으로 기록합니다.
         * @details 실패는 이 리더의 오류(`Rig.Rig`)로 옮기고 리더는 실패 상태가 된다. 없을 때 선택이면 @p inoutValue 그대로 true 다.
         */
        template <typename T>
        [[nodiscard]] bool readAttribute( string_view key, Requirement requirement, T& inoutValue );
        /** @brief 칸 이름의 자식 요소 안에 `<item>` 으로 늘어놓은 이름 목록을 읽습니다. 비었거나 빈 이름(철자 `none` 포함)이 있으면 실패입니다. */
        [[nodiscard]] bool readNameList( string_view key, Requirement requirement, vector<hashed_string>& outListValue );
        /** @brief 객체 목록을 꺼냅니다. 없으면 무효 목록입니다. 원소가 `<item>` 이 아니면 실패입니다. */
        RigXMLList readArray( string_view key, Requirement requirement );
        /** @brief 객체 하나(칸 이름의 자식 요소)를 꺼내고 칸 이름을 읽은 것으로 기록합니다. 없으면 무효 노드이고 필수면 실패로 둡니다. */
        XMLNode readObject( string_view key, Requirement requirement );
        /**
         * @brief 이 요소의 속성을 리플렉션 칸 구조체(@p pInstance, @p typeInfo) 하나로 읽습니다(`XMLFields::readProperties` — RigNodeParams.h). 칸의 키는 읽은 것으로 기록합니다.
         * @details 모르는 키는 `finish` 가 손으로 읽은 키와 함께 한 번에 낸다. 칸 오류(필수 · 값 · 범위)는 이 리더의 오류(`Rig.Rig`)로 남고 리더는 실패 상태가 된다.
         */
        [[nodiscard]] bool readProperties( void* pInstance, const void* pDefaults, const TypeInfo& typeInfo );
        /**
         * @brief `readProperties` 의 타입 지정 버전입니다. 새 `TParams{}` 에 읽어 돌려준다(`auto [params, bOk] = reader.readProperties<TParams>()`).
         * @details `XMLFields::readProperties<TDef>` 와 같은 계약이다. 출력 인자가 없어 값을 먼저 넣고 부를 수 없고, 지금 값을 지키는 읽기는 `overlayProperties` 다.
         */
        template <typename TParams>
        [[nodiscard]] PropertyReadResult<TParams> readProperties()
        {
            PropertyReadResult<TParams> result{};
            const TParams               defaults{};
            result._bValid = readProperties( &result._value, &defaults, *TParams::StaticType() );
            return result;
        }
        /** @brief `readProperties` 와 같되 적지 않은 칸은 @p inoutParams 의 지금 값을 둡니다(`XMLFields::overlayProperties`, 부르는 쪽이 정한 기본값 위에 읽기). */
        template <typename TParams>
        [[nodiscard]] bool overlayProperties( TParams& inoutParams )
        {
            const TParams current = inoutParams; // 지금 값을 기본값으로 넘기면 적지 않은 칸이 그대로 남는다
            return readProperties( &inoutParams, &current, *TParams::StaticType() );
        }

        /** @brief 오류를 남기고 실패로 둡니다. */
        void fail( string_view message );
        /** @brief `fail` 의 서식 판입니다(`%#` 자리, 256 바이트에서 자른다). */
        template <typename... Args>
        void failFormat( string_view format, Args&&... args )
        {
            StringBuilder<constant::buffer::kMax256> message;
            message.appendFormat( format, std::forward<Args>( args )... );
            fail( message.view() );
        }
        /** @brief 모르는 속성 · 자식을 오류로 내고 지금까지 성공했는지 반환합니다. */
        [[nodiscard]] bool finish();
        bool               isOk() const { return _bOk == SW_TRUE; }
        ValidationContext& getIssues() const { return _issues; }

    private:
        XMLNode            _element; ///< 값으로 보관한다. 핸들이라 복사가 싸다.
        vector<string>     _listUsedKey;
        ValidationContext& _issues;
        uint8              _bOk;
    };

    // `readAttribute` 가 받는 형식이다(RigNode.cpp 가 인스턴스화한다).
    extern template SW_API_EXTERN_TEMPLATE bool RigXMLReader::readAttribute<int32>( string_view, Requirement, int32& );
    extern template SW_API_EXTERN_TEMPLATE bool RigXMLReader::readAttribute<uint32>( string_view, Requirement, uint32& );
    extern template SW_API_EXTERN_TEMPLATE bool RigXMLReader::readAttribute<float32>( string_view, Requirement, float32& );
    extern template SW_API_EXTERN_TEMPLATE bool RigXMLReader::readAttribute<bool>( string_view, Requirement, bool& );
    extern template SW_API_EXTERN_TEMPLATE bool RigXMLReader::readAttribute<float3>( string_view, Requirement, float3& );
    extern template SW_API_EXTERN_TEMPLATE bool RigXMLReader::readAttribute<quaternion>( string_view, Requirement, quaternion& );
    extern template SW_API_EXTERN_TEMPLATE bool RigXMLReader::readAttribute<hashed_string>( string_view, Requirement, hashed_string& );
} // namespace sw

namespace sw
{
    /** @brief 노드를 스켈레톤과 대상에 바인딩하는 컨텍스트입니다(게임 스레드에서 리그를 붙일 때 한 번 씁니다). */
    struct SW_API RigBindContext
    {
        const Skeleton* _pSkeleton{ nullptr };
        RigInstance*    _pInstance{ nullptr };
        string_view     _label{};

        /** @brief 본 번호입니다. 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool findBone( const hashed_string& name, uint32& outBone ) const;
        /** @brief 대상 번호입니다. 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool findTarget( const hashed_string& name, uint32& outTarget ) const;
        /** @brief 본 목록을 번호로 바꿉니다. @p bChain 이면 사슬의 각 본이 다음 본의 조상인지 검사합니다. */
        [[nodiscard]] bool findBones( const vector<hashed_string>& listName, vector<uint32>& outListBone, bool bChain ) const;
    };
} // namespace sw

namespace sw
{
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
        /** @brief 종류 이름입니다 — 이 노드를 만든 등록부(`RigNodeRegistrySubsystem::createNode`)가 등록 이름을 적고 복제가 물려받는다. 노드마다 이름을 다시 적지 않는다(등록 이름과 어긋날 수 없다). */
        const hashed_string& getTypeName() const { return _typeName; }
        /** @brief 노드 자기 키를 읽습니다(공통 키는 에셋이 읽었습니다). */
        [[nodiscard]] virtual bool parse( RigXMLReader& reader ) = 0;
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
        [[nodiscard]] bool getOutputValue( const hashed_string& output, float32& outValue ) const;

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
        const optional<int32>& getMaxLODGrade() const { return _common._maxLODGrade; }
        /** @brief 공통 키(name, weight, weight_curve, weight_slot, max_lod, enabled — 적지 않으면 켜짐)를 읽습니다(에셋이 호출합니다). */
        [[nodiscard]] bool parseCommon( RigXMLReader& reader );

    protected:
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
        friend class RigNodeRegistrySubsystem;

        hashed_string _typeName; ///< 등록 이름. 등록부만 적는다
    };
} // namespace sw
