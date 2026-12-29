/**
 * @file Component.h
 * @brief GameObject 에 붙는 컴포넌트의 기반 클래스와 TickGroup, TickPhase 정의입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/PhysicsHandle.h"

#include "Foundation/Base/ComponentHandle.h"
#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AnimatedValue;
    struct ComponentPoolEntry;

    class GameObject;
    class GameObjectManager;
    class Hasher;
    class SceneComponent;
    struct SceneLinkTransform;
    class TickContext; // 틱 콜백은 참조로만 받는다 — 정의(`TickContext.h`)는 몸체를 쓰는 .cpp 가 include 한다(헤더 팬인 다이어트)
    /**
     * @enum TickGroup
     * @brief 한 프레임 안에서 컴포넌트 틱이 도는 순서 슬롯입니다.
     * @details 이름대로 물리 파이프라인 단계(언리얼의 ETickingGroup)를 뜻한다. 물리는 DuringPhysics 와 PostPhysics 사이에 한 번 step 한다.
     *          프레임 안에서 어느 단계가 무엇을 보는지는 프레임 단계 열거형 `SceneFrameStep`(`Engine/World/Object/GameObject/Tick/SceneFrameStep.h`) 한 곳에 있다.
     */
    ENUM()
    enum class TickGroup : uint8
    {
        PrePhysics,    ///< 이른 업데이트 단계
        DuringPhysics, ///< 기본 tick 단계
        PostPhysics,   ///< 늦은 업데이트 단계
        PostUpdate,    ///< 렌더 직전 등 최종 단계
        Count,         ///< 끝 표식(그룹의 수)이라 그룹이 아니다
    };

    /**
     * @enum TickPhase
     * @brief 같은 TickGroup 안의 세부 실행 단계입니다. 단계는 64 간격이고, 서브틱 우선순위(0..`kMaxTickPriority`)는 한 단계 안에서의 순서입니다.
     * @details 한 오브젝트 안의 컴포넌트 틱 순서를 정하는 수단이다(UE 의 컴포넌트 틱 순서 · Unity 의 Script Execution Order 자리). 같은 프레임, 같은 그룹 안에서 (단계, 우선순위) 순으로 돈다.
     *          오브젝트 사이 순서는 그룹(`TickGroup`)이나 틱 선행 조건(`addTickPrerequisite`)으로 정한다.
     *          예: 래그돌 합성이 애니메이션 평가 뒤에 와야 하는 컴포넌트는 `registerSubTick( TickGroup::PrePhysics, id, TickPhase::Late )` 로 등록한다.
     */
    ENUM()
    enum class TickPhase : uint8
    {
        Early    = 0,   ///< 선행 연산 (데이터 준비, 물리 전처리)
        Normal   = 64,  ///< 기본 연산 (일반 게임플레이)
        Late     = 128, ///< 후행 연산 (래그돌 합성, 소켓 어태치먼트)
        Finalize = 192, ///< 최종 연산 (GPU 버퍼 업로드, LOD 계산)
    };

    /** @brief 서브틱 우선순위의 상한입니다. 넘으면 이 값으로 제한하며, 단계(64 간격)를 넘어 다음 단계로 가지 않습니다. */
    inline constexpr uint8 kMaxTickPriority = 63;

    /**
     * @enum SubTickThread
     * @brief 서브틱이 도는 자리입니다(`Component::registerSubTick`). 언리얼 `FTickFunction::bRunOnAnyThread` 자리다.
     * @details 틱은 자기 오브젝트만 읽고 쓴다. 남을 읽고 쓰고 지우는 일은 게임 스레드 서브틱으로 선언하거나 틱 뒤 작업(`TickContext::deferPostTick…`)으로 미룬다 —
     *          둘은 같은 틱 뒤 큐라 순서 규칙이 하나다(`DeferredDelegateQueue`). 대상이 정해져 있으면 선행 조건(`addTickPrerequisite`)으로 그 순서를 선언한다.
     */
    ENUM()
    enum class SubTickThread : uint8
    {
        AnyThread,  ///< 병렬 디스패치의 워커(기본) — 자기 오브젝트만 읽고 쓴다
        GameThread, ///< 같은 프레임의 적용 단계(틱 뒤 큐)에 게임 스레드에서 (디스패치 순번, 오브젝트 id) 순으로 하나씩 돈다 — 구조가 풀려 있어 남을 읽고 쓰고 지워도 된다
    };

    /**
     * @struct SubTickHandle
     * @brief 컴포넌트의 틱 하나를 식별하는 핸들이며, 선행 조건(prerequisite)을 연결할 때 씁니다. `_subTickID` 가 0 이면 주 틱 `onTick` 입니다.
     */
    struct SubTickHandle
    {
        uint64 _componentID{ 0 };
        uint32 _subTickID{ 0 };
        /**
         * @brief 그 컴포넌트를 가진 오브젝트입니다. 비교와 해시에는 쓰지 않습니다.
         * @details 레지스트리가 선행 조건이 가리키는 항목을 씬 전체에서 찾지 않고 이 오브젝트에서만 찾는 데 쓴다. 0 이면(빈 핸들 · 매니저에 등록되지 않은 오브젝트)
         *          선행 조건으로 받지 않는다.
         */
        uint64 _objectID{ 0 };

        constexpr bool isValid() const
        {
            return _componentID != 0;
        }

        constexpr bool operator==( const SubTickHandle& other ) const
        {
            return _componentID == other._componentID && _subTickID == other._subTickID;
        }

        constexpr bool operator!=( const SubTickHandle& other ) const
        {
            return ( *this == other ) == false;
        }

        /** @brief 해시 표 키의 해시입니다(`DefaultHash` 가 부른다, 프로세스 안에서만 쓴다). `operator==` 와 같은 두 칸만 섞는다. */
        [[nodiscard]] uint64 computeHash() const { return Hash::compute<HashAlgorithm::Local>( _componentID, _subTickID ); }
    };

    /**
     * @enum TickPrerequisiteType
     * @brief 틱 선행 조건이 무엇을 기다리는지입니다(`Component::addTickPrerequisite` 의 필수 인자 — 기본값이 없어 부르는 쪽이 고른다).
     * @details 틱 중 트랜스폼 쓰기는 대기 칸에 쌓였다가 게임 스레드가 적용해야 보인다. 그래서 선행이 쓴 자리를 읽는 간선은 레벨 장벽(그 앞에서 적용)이
     *          있어야 하고, 순서만 필요한 간선(선행이 고친 자기 멤버를 직접 읽거나 그냥 뒤에 돌면 되는 규칙 틱)은 태스크 간선(`TaskHandle::runAfter`)으로
     *          충분하다 — 장벽 · 적용 없이 선행이 끝나는 대로 돈다. 언리얼은 쓰기가 즉시라 이 구분이 없다(틱 함수 간선 하나). 여기서는 대기 칸 때문에 고른다.
     */
    ENUM()
    enum class TickPrerequisiteType : uint8
    {
        OrderOnly,   ///< 선행이 먼저 끝나기만 하면 된다 — 같은 레벨 안의 태스크 간선
        ReadsWrites, ///< 선행이 이번 틱에 쓴 트랜스폼을 읽는다 — 다음 레벨로, 그 앞에서 대기 쓰기를 적용한다
    };

    /** @struct SubTickPrerequisite @brief 틱(주 틱 · 서브틱) 선행 조건 하나입니다. 기다릴 틱과 그 종류를 담고, 같은 틱을 두 번 걸면 종류만 바뀐다. */
    struct SubTickPrerequisite
    {
        SubTickHandle        _handle{};
        TickPrerequisiteType _type{ TickPrerequisiteType::ReadsWrites };
    };

    /**
     * @brief 부모에 붙이거나 뗄 때 무엇을 유지할지 정합니다(언리얼의 `EAttachmentRule`, 유니티의 `SetParent( parent, worldPositionStays )`).
     * @details `KeepRelative` 는 로컬 값을 그대로 두므로 새 부모를 따라 월드 위치가 바뀐다. 상태 로드와 코드의 기본값이며, 저장된 로컬은 부모 기준이기 때문이다.
     *          `KeepWorld` 는 월드 위치를 유지하도록 로컬 값을 다시 계산한다. 에디터에서 부모를 바꾸거나 떼어 낼 때 쓴다.
     *          이때 `KeepRelative` 로 부모를 바꾸면 계층 창에서 끌어 놓은 오브젝트가 새 부모만큼 튄다.
     */
    ENUM()
    enum class AttachRule : uint8
    {
        KeepRelative,
        KeepWorld,
    };

    /**
     * @struct SubTickRecord
     * @brief 컴포넌트에 등록된 서브틱 하나의 메타데이터와 선행 조건 정보입니다.
     * @details 활성 플래그는 둘이다. `_bActive` 는 틱 레지스트리가 읽는 값이라 틱 중이면 틱이 끝난 뒤에 바뀐다.
     *          `_bRunnable` 은 실행 직전에 보는 값이라 틱 중에도 바로 바뀐다. 다른 워커가 쓰므로 원자값이다.
     *          틱 동안 목록의 구조는 바뀌지 않으므로(구조 변경은 미룬다) 원소를 가리키는 포인터를 써도 된다.
     *          서브틱 1~63 은 컴포넌트의 원자 마스크가 같은 일을 O(1) 로 처리한다. `_bRunnable` 은 64 번부터의 원본이다.
     */
    struct SubTickRecord
    {
        uint32                      _subTickID;
        Duration                    _interval; ///< 주기. 0 이면 매 프레임
        TickGroup                   _group;
        TickPhase                   _phase;
        uint8                       _priority;
        uint8                       _bActive;
        reflected_atomic<uint8>     _bRunnable; ///< 목록 재배치 · 복사가 값만 옮긴다(복사되는 원자 값)
        SubTickThread               _thread;    ///< 도는 자리. 틱 레지스트리가 항목의 일괄 함수를 고를 때 읽는다
        vector<SubTickPrerequisite> _listPrerequisite;

        SubTickRecord()
            : _subTickID{ 0 }
            , _interval{}
            , _group{ TickGroup::DuringPhysics }
            , _phase{ TickPhase::Normal }
            , _priority{ 0 }
            , _bActive{ SW_TRUE }
            , _bRunnable{ SW_TRUE }
            , _thread{ SubTickThread::AnyThread }
            , _listPrerequisite{}
        {
        }

        /** @brief 지금 실행해도 되면 true 입니다. 틱 중에 다른 스레드가 바꿀 수 있습니다. */
        bool isRunnable() const { return _bRunnable.load( std::memory_order_acquire ) == SW_TRUE; }
        /** @brief 실행 여부를 바로 바꿉니다. 틱 중에도 부를 수 있습니다. */
        void setRunnable( bool bRunnable ) { _bRunnable.store( bRunnable ? SW_TRUE : SW_FALSE, std::memory_order_release ); }
    };

    /**
     * @class SubTickTable
     * @brief 컴포넌트 하나의 서브틱 표입니다 — 등록된 서브틱 · 틱마다의 선행 조건 · 실행 마스크. 주인과 틱 중 규칙은 모른다(미루기 · 틱 항목 다시 짓기는 `Component` 가 한다).
     * @details 맨 앞의 id 0 칸은 주 틱 선행 조건만 든다. 처음 걸 때 만들어 컴포넌트 크기를 늘리지 않는다. 실행 여부는 틱 중에 다른 워커가 바꾸므로 원자값이고
     *          (1~63 은 마스크, 64 번부터는 `SubTickRecord::_bRunnable`), 목록의 모양은 틱 동안 바뀌지 않는다.
     */
    class SW_API SubTickTable
    {
    public:
        SubTickTable();

        /** @brief 서브틱이 실행 가능하면 true 입니다(63 번까지 O(1)). 주 틱(0)은 false 입니다. */
        bool isActive( uint32 subTickID ) const
        {
            if ( subTickID == 0 )
                return false;
            if ( subTickID < kMaskCount )
                return ( _activeMask.load( std::memory_order_relaxed ) & ( 1ULL << subTickID ) ) != 0;
            return isActiveSlow( subTickID );
        }
        bool isGameThread( uint32 subTickID ) const;
        /** @brief 서브틱이 하나라도 등록되어 있으면 true 입니다(주 틱 칸은 세지 않는다). */
        bool hasSubTicks() const { return _listRecord.size() > getMainTickSlotCount(); }
        /** @brief 틱 @p subTickID(0 이면 주 틱)의 선행 조건 목록입니다. 그 틱의 칸이 없으면 nullptr 입니다. */
        const vector<SubTickPrerequisite>* findPrerequisites( uint32 subTickID ) const;
        /** @brief 등록된 서브틱마다 @p func( const SubTickRecord& ) 를 부릅니다. 주 틱 칸은 건너뜁니다. */
        template <typename TFunc>
        void forEach( TFunc&& func ) const
        {
            for ( size_t index = getMainTickSlotCount(); index < _listRecord.size(); ++index )
            {
                func( _listRecord[index] );
            }
        }

        /** @brief 서브틱을 등록하고 켭니다. 이미 있으면 설정만 바꾸고 선행 조건은 그대로 둡니다. */
        void add( uint32 subTickID, TickGroup group, TickPhase phase, uint8 priority, Duration interval, SubTickThread thread );
        /** @brief 서브틱을 뺍니다. 있었으면 true 입니다. */
        bool remove( uint32 subTickID );
        /** @brief 실행 여부를 바로 바꿉니다. 틱 중에도 부를 수 있습니다. */
        void setRunnable( uint32 subTickID, bool bRunnable );
        /** @brief 선행 조건을 겁니다. 같은 틱이 이미 걸렸으면 종류만 바꿉니다. 등록하지 않은 서브틱이면 false 입니다. @p outbChanged 는 표가 바뀌었는지입니다. */
        [[nodiscard]] bool addPrerequisite( uint32 subTickID, const SubTickHandle& prerequisiteHandle, TickPrerequisiteType type, bool& outbChanged );
        /** @brief 선행 조건 하나를 뺍니다. 있었으면 true 입니다. */
        bool removePrerequisite( uint32 subTickID, const SubTickHandle& prerequisiteHandle );

    private:
        static constexpr uint32 kMaskCount = 64; ///< 마스크가 uint64 다

        bool isActiveSlow( uint32 subTickID ) const;
        /** @brief 맨 앞에 주 틱 선행 조건 칸(id 0)이 있으면 1, 없으면 0 입니다. */
        size_t getMainTickSlotCount() const { return ( _listRecord.empty() == false && _listRecord.front()._subTickID == 0 ) ? 1 : 0; }

    private:
        atomic<uint64>        _activeMask; ///< 서브틱 1~63 의 실행 여부
        vector<SubTickRecord> _listRecord; ///< 등록된 서브틱. 맨 앞의 id 0 칸은 주 틱 선행 조건만 든다
    };

    /**
     * @struct OverlapInfo
     * @brief 겹침 시작과 끝 이벤트 하나의 정보입니다. 상대 오브젝트, 어느 콜라이더끼리 겹쳤는지(트리거 여부), 닿은 시점을 담습니다(언리얼 `OnComponentBeginOverlap` 의 인자).
     * @details 겹침은 오브젝트 쌍마다 한 번이다(`PhysicsOverlapTracker`: 몸이 여럿인 상대도 진입 한 번, 마지막 몸이 나갈 때 이탈 한 번). 다만 트리거 여부는 따로 센다.
     *          오브젝트 하나에 막는 콜라이더와 트리거(감지 범위)가 함께 있으면 같은 상대에게서 이벤트 둘이 올 수 있으므로, 받는 쪽은 트리거 여부로 구분한다.
     *          예를 들어 투사체는 상대의 트리거에 막히지도 피해를 주지도 않는다. 바디 칸은 그 쌍에서 마지막으로 알린 바디다.
     */
    struct OverlapInfo
    {
        GameObject*            _pOther{ nullptr };       ///< 상대 오브젝트. 끝 이벤트에서 상대가 이미 사라졌으면 nullptr
        PhysicsBodyHandle      _selfBody{};              ///< 이 오브젝트 쪽 바디다(트리거 · 2D 콜라이더의 센서). 히트 존이나 래그돌 뼈를 구분한다
        PhysicsBodyHandle      _otherBody{};             ///< 강체 물리의 트리거면 상대 쪽 바디
        float32                _hitFraction{ 1.0f };     ///< 이번 물리 step 안에서 닿은 시점(0..1)이다. 연속 바디가 쓸려 가며 닿은 시작 이벤트만 1 보다 작다
        uint8                  _bSelfTrigger        : 1; ///< 이 오브젝트 쪽 콜라이더가 트리거인지
        uint8                  _bOtherTrigger       : 1; ///< 상대 쪽 콜라이더가 트리거인지
        uint8                  _bOtherSpawnedInside : 1; ///< 시작 이벤트가 상대의 첫 바디가 든 첫 물리 스텝에서 왔다 — 상대가 이 겹침 안에서 생겼다(스폰 · 로그인 · 불러오기 · 셀 오름). 다시 켜짐 · 바디 다시 짓기 · 순간 이동은 아니다
        [[maybe_unused]] uint8 _reserved            : 5;

        /** @brief 상대가 없고 막는 콜라이더끼리 겹친 상태로 만듭니다. */
        OverlapInfo() noexcept
            : _bSelfTrigger{ SW_FALSE }
            , _bOtherTrigger{ SW_FALSE }
            , _bOtherSpawnedInside{ SW_FALSE }
            , _reserved{ 0 } {}
    };

    /**
     * @struct CollisionInfo
     * @brief 강체 물리의 막는 접촉 하나의 정보입니다(유니티의 `Collision`, 언리얼의 `FHitResult` 에 해당). 2D 접촉은 Z = 0 입니다.
     * @details 접촉은 바디 쌍마다 발생한다. 래그돌이나 컴파운드처럼 한 오브젝트에 바디가 여럿이면 `_selfBody` 로 어느 바디(뼈, 파편)인지 구분한다.
     *          `_impulse` 는 충격량의 크기(뉴턴초)다. 시작 이벤트는 부딪힌 충격, 유지 이벤트는 그 스텝의 충격량, 끝 이벤트는 0 이며, 피해, 파괴, 소리 세기에 쓴다.
     */
    struct CollisionInfo
    {
        GameObject*       _pOther{ nullptr }; ///< 상대 오브젝트. 상대가 오브젝트에 속하지 않거나 사라졌으면 nullptr
        PhysicsBodyHandle _selfBody{};        ///< 이 오브젝트 쪽 바디
        PhysicsBodyHandle _otherBody{};       ///< 상대 쪽 바디
        float3            _point{};           ///< 대표 접촉점(월드)
        float3            _normal{};          ///< 이 오브젝트에서 상대를 향하는 법선(월드)
        hashed_string     _otherSurface{};    ///< 닿은 상대 셰이프의 물리 재질 이름(비면 셰이프가 적지 않은 것 — `SurfaceSample::resolveMaterialName` 이 표면 종류로 바꾼다)
        float32           _impulse{ 0.0f };   ///< 접촉 충격량 크기(뉴턴초)
        bool              _bIs2D{ false };    ///< 2D 물리 씬의 접촉이면 true
    };

    /**
     * @struct HitInfo
     * @brief 이 오브젝트가 맞았을 때의 정보입니다. 근접 판정(애니메이션 알림의 칼 궤적)이나 무기 레이캐스트가 만듭니다(언리얼의 `FHitResult` 와 `TakeDamage` 인자에 해당).
     * @details 엔진은 체력을 모른다. 피해(`_damage` × `_damageMultiplier`)를 어떻게 쓸지는 받는 컴포넌트(게임의 체력, 래그돌의 움찔)가 정한다.
     *          히트 존은 맞은 바디로 고른다(래그돌과 히트박스는 물리 에셋, 강체는 히트 존 속성). 2D 에서 맞으면 Z = 0 이다.
     *          치명인지는 맞음에 싣지 않는다. 쓰러지게 한 맞음은 따로 치명 사건(`GameObjectEvents::_fatalHitReceived`)으로 한 번 더 온다.
     */
    struct HitInfo
    {
        GameObject*       _pInstigator{ nullptr };   ///< 때린 오브젝트(없으면 nullptr)
        PhysicsBodyHandle _body{};                   ///< 맞은 바디
        hashed_string     _zone{};                   ///< 히트 존 이름(없으면 빈 이름)
        hashed_string     _type{};                   ///< 때린 것의 이름이다(알림 이름이나 무기 종류)
        float3            _point{};                  ///< 맞은 점(월드)
        float3            _normal{};                 ///< 맞은 면의 법선(월드)
        float3            _direction{};              ///< 때린 방향(월드, 단위)
        float32           _damage{ 0.0f };           ///< 기본 피해
        float32           _damageMultiplier{ 1.0f }; ///< 히트 존 배율
        float32           _impulse{ 0.0f };          ///< 맞은 바디에 줄 충격량 크기(뉴턴초)
        optional<uint32>  _bodyIndex{};              ///< 래그돌이나 히트박스의 바디 번호(물리 에셋 순서). 없으면 비어 있다
        bool              _bIs2D{ false };           ///< 2D 물리 씬에서 맞았으면 true
    };

    /**
     * @struct AnimationNotifyInfo
     * @brief 애니메이션 알림이 이 오브젝트의 컴포넌트에 보내는 게임플레이 이벤트입니다(알림 테이블의 `AbilityEvent` 처리기이며, 언리얼 AnimationNotify 의 이벤트에 해당).
     */
    struct AnimationNotifyInfo
    {
        hashed_string        _notify{};                               ///< 클립의 알림 이름
        hashed_string        _event{};                                ///< 알림 테이블이 정한 이벤트 이름
        float32              _weight{ 1.0f };                         ///< 알림을 울린 클립의 블렌딩 가중치
        AnimationNotifyPhase _phase{ AnimationNotifyPhase::Instant }; ///< 구간 알림이면 시작인지 끝인지 나타낸다
    };

    /**
     * @brief 풀 반환 계약의 답입니다(`Component::resetToSpawnState`). 언리얼 Lyra 의 풀 반환 · 유니티 `IPoolable.OnReturn` 의 자리입니다.
     * @details 기본은 `Unsupported` 다 — 되돌리기를 구현하지 않은 컴포넌트가 붙은 프리팹은 풀(`PrefabPool`)이 받지 않는다(오류로 멈추고 매번 스폰으로 물러서지 않는다).
     */
    ENUM()
    enum class SpawnStateReset : uint8
    {
        Unsupported = 0, ///< 되돌리기를 모른다 — 이 컴포넌트가 붙은 프리팹은 풀 정책으로 쓸 수 없다
        Reset,           ///< 스폰 상태로 되돌렸다
    };

    class SpawnedChildKey;

    /**
     * @class Component
     * @brief GameObject 에 기능과 데이터를 덧붙이는 컴포넌트의 기반 클래스입니다.
     * @details 리플렉션에는 만들 수 없는 기반(`Abstract`)으로 등록한다. 팩토리가 없어 이름으로 붙일 수 없다.
     *          등록하지 않으면 모든 컴포넌트의 부모 체인이 여기서 끊긴다(`SceneComponent : Component` 의 부모가 "없음"이 된다).
     */
    REFLECT( Abstract, Category = "Core", DisplayName = "Component", Tooltip = "Base of every component" )
    class SW_API Component
    {
        friend class GameObject;
        friend class GameObjectRegistry;      ///< 해체(`destroyComponentInstance`)가 `_pPoolEntry` 의 풀로 반납한다
        friend class ComponentPoolTable;      ///< 버킷에 넣고 빼며 `_poolEntrySlot` 을 맞춘다
        friend class ComponentStableKey;      ///< 고정 지역 id(`_localID`)를 굳히는 곳은 여기 하나다
        friend class GameObjectManager;       ///< 등록 · 로드 뒤 처리(`dispatchRegister` · `markPostLoadPending` · `dispatchPostLoad`)와 월드 원점 이동을 알린다
        friend class ComponentBeginPlayQueue; ///< 미뤄 둔 시작(`dispatchBeginPlay`)을 보낸다
        friend class ObjectStateBatch;        ///< 상태 묶음을 다 읽은 뒤 `dispatchPostLoad` 를 부른다
        friend class ComponentRegistry;       ///< 목록 칸(`getRegistryChannel`)과 인터페이스 포트(`findInterfacePort`)를 읽는다
        friend class TickRegistry;            ///< 틱 항목을 지을 때 서브틱 · 선행 조건 · 셀 표시를 읽는다

    public:
        REFLECT_BODY();

        /**
         * @brief 병렬 틱 중 남의 오브젝트가 읽어도 되는 형식이면 true 입니다 — 틱 중에 바뀌지 않는(틱 뒤에만 쓰는) 상태만 내는 파생 형식이 덮습니다.
         * @details 남 읽기의 길(`GameObject::getTickSafeComponent` · `TickContext::readOther`)이 컴파일 시간에 본다. 유니티 잡의 `[ReadOnly]` 접근 선언,
         *          언리얼 Mass 처리기의 읽기 요구 선언과 같은 자리다. 기본은 false — 남의 컴포넌트를 `getComponent` 로 찾으면 병렬 틱 검사가 멈춘다.
         */
        static constexpr bool kTickReadSafe = false;
        /**
         * @brief RuntimeState 칸을 상태 바이트(`StateIO::reflected` · `reflectedAs`)로만 싣는 형식이면 true 입니다. 상태 바이트의 루트가 되는 기반이 같은 이름으로 가립니다.
         * @details 컴포넌트 칸은 보통 오브젝트 상태(`ObjectStateSerializer`)가 나르고 핸들은 저장 id 로 옮긴다. 상태 바이트는 핸들을 싣지 못해 칸 규칙이 다르다.
         *          그래서 이 표시가 없는 컴포넌트로 `reflected` · `reflectedAs` 를 부르면 컴파일이 진다(StateIO.h). 표시는 `TypeDescFlag::StateBytesRoot` 로 형식 정보에도 실려
         *          전수 테스트가 상태 바이트로 오는 컴포넌트를 이것으로 고른다. 표시를 켠 형식의 RuntimeState 칸은 오브젝트 상태가 싣지 않으므로(`PropertySerializer::shouldSerializeProperty`)
         *          자기 상태 코덱(`serializeState`)이나 그 칸을 함께 싣는 다른 컴포넌트의 코덱이 있어야 한다.
         */
        static constexpr bool kStateBytesRoot = false;
        /**
         * @brief 주 틱(`onTick`)의 그룹입니다 — 파생 형식이 같은 이름으로 가립니다(`static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;`).
         * @details 붙일 때(`GameObject::addComponent`) 형식에서 한 번 읽고 그 뒤로 바뀌지 않는다. 언리얼 `PrimaryComponentTick.TickGroup`(생성자에서 정한다) · 유니티
         *          `[UpdateInGroup]` 과 같은 자리다. 예전에는 컴포넌트 70 여 개가 `onBeginPlay` 에서 정해, 플레이 시작 없이 틱하는 편집 중 씬에서는 모두 기본 그룹에서 돌았다
         *          (뒤 그룹에서 남을 읽던 컴포넌트가 같은 그룹이 되어 병렬 읽기 검사가 멈췄다). 서브틱의 그룹은 등록할 때 정한다(`registerSubTick`).
         */
        static constexpr TickGroup kTickGroup = TickGroup::DuringPhysics;
        /**
         * @brief 주 틱(`onTick`)의 주기입니다. 파생 형식이 같은 이름으로 가립니다(`static constexpr Duration kTickInterval = Duration::fromMilliseconds( 200 );`). 0 이면 매 프레임입니다.
         * @details 붙일 때 형식에서 한 번 읽고 바뀌지 않는다(`kTickGroup` 과 같은 길). 틱 시간은 찬 주기 수 × 주기이고 `TickContext::getIntervalCount` 가 그 수다.
         *          차례 · 위상의 셈은 `TickSchedule.h` 한 곳이다 — 컴포넌트가 남은 시간을 손으로 세지 않는다. 언리얼 `PrimaryComponentTick.TickInterval` 자리다
         *          (유니티 `Update` · Godot `_process` 는 주기가 없어 손 타이머를 든다). 주기가 인스턴스마다 다르면 서브틱(`registerSubTick`)의 주기를 쓴다.
         *          파생 형식의 가리는 선언은 별칭이 아니고 설정이다. 지우면 이 0 을 물려받는다. 걸음 수를 세는 형식은 `getIntervalCount( *this )` 가 선언을 요구해 컴파일이 멈춘다.
         */
        static constexpr Duration kTickInterval = Duration::zero();
        /**
         * @brief 고정 걸음(60 Hz)마다 한 번 도는 주기입니다. 지연 · 간격을 걸음 수로 세는 기믹이 `kTickInterval` 에 적는다(프레임 시간과 무관하게 같은 걸음).
         * @details `kTickInterval = kFixedStepTickInterval` 은 같은 값의 별칭처럼 보여도 그 형식의 주기 설정이다. 걸음 수 셈(`TickSchedule::computeIntervalCount`)도 형식의 `kTickInterval` 로 한다.
         */
        static constexpr Duration kFixedStepTickInterval = Duration::fromSeconds( constant::time::kDefaultFixedStepSeconds );
        /** @brief 주 틱(`onTick`)의 틱 id 입니다. 서브틱 id 는 1 부터다(`registerSubTick` 이 0 을 거절한다). 선행 조건 · 핸들이 주 틱과 서브틱을 이 id 하나로 가른다. */
        static constexpr uint32 kMainTickID = 0;

        /**
         * @brief 주인 @p owner 의 컴포넌트를 만듭니다. 컴포넌트는 주인 없이 존재하지 않고 주인은 바뀌지 않습니다(`GameObject::addComponent` 가 자신을 넘긴다).
         * @details 파생 생성자는 첫 인자로 받아 기반에 넘깁니다. 생성자 안에서는 아직 매니저 장부에 붙기 전이라 컴포넌트 id 가 0 입니다.
         */
        explicit Component( GameObject& owner );

        /** @brief 복사를 금지합니다. */
        Component( const Component& ) = delete;
        /** @brief 대입을 금지합니다. */
        Component& operator=( const Component& ) = delete;

        /**
         * @brief 옮기지 않습니다. 컴포넌트는 풀 안의 제자리에서 만들고 없앱니다.
         * @details 컴포넌트를 옮기는 코드는 없다. 옮기면 원본과 사본이 같은 `_componentID` 를 가지고, `findComponentByID` 가
         *          어느 쪽이든 반환할 수 있으므로 막는다. 파생 타입도 이동 연산을 선언하지 않는다.
         * @see SceneComponent 도 계층 포인터가 얽혀 있어 같은 이유로 막혀 있다.
         */
        Component( Component&& other )            = delete;
        Component& operator=( Component&& other ) = delete;

        /** @brief 가상 소멸자입니다. 해체는 GameObjectManager::destroyComponentInstance 가 맡으며, 해제 콜백 호출, 소멸, 풀 반납 순서로 진행합니다. */
        virtual ~Component() = default;

        /** @brief `onBeginPlay` 가 불렸고 아직 `onEndPlay` 가 불리지 않았으면 true 입니다. */
        bool hasBegunPlay() const { return _bHasBegunPlay == SW_TRUE; }
        // 겹침 · 접촉 · 맞음 · 애니메이션 알림은 가상 함수가 아니다 — 듣는 컴포넌트만 `onRegister` 에서 `GameObjectEvents::listen` 으로 구독한다(`GameObjectEvents.h`).
        // 모든 컴포넌트에 빈 가상 호출을 훑던 유니티식 메시지 대신 언리얼 액터 델리게이트 자리를 골랐다(듣지 않는 컴포넌트에는 비용이 없다).
        /** @brief `onRegister` 가 불렸고 `onUnregister` 는 아직 불리지 않았으면 true 입니다. 게임 코드가 묻는 수명 상태라 `hasBegunPlay` 와 함께 공개로 둔다. */
        bool isRegistered() const { return _bRegistered == SW_TRUE; }
        /**
         * @brief 실행 중에 다른 쪽이 붙인 파생 컴포넌트로 표시합니다(`GameObject::setTransient` 의 컴포넌트 판 — 언리얼 `RF_Transient` 컴포넌트 · 유니티 `HideFlags.DontSave`). 저장되지 않는 실행 상태입니다.
         * @details 오브젝트 상태의 모든 저장(저작 · 세이브 · 스냅샷 · 되돌리기 · 복제)과 컴포넌트 상태 · 씬 상태 해시가 건너뛴다 — 붙인 쪽이 다시 붙이므로 상태가 아니다. 저장에 들면 불러온 뒤 저작한
         *          것처럼 남아 붙인 쪽이 떼지 못한다. 붙인 직후 게임 스레드에서, 병렬 틱 밖에서만 부른다(틱 워커가 읽는 비트와 같은 바이트다).
         */
        void setTransient( bool bTransient ) { _bTransient = bTransient ? SW_TRUE : SW_FALSE; }
        /** @brief 실행 중에 붙은 파생 컴포넌트면 true 입니다(`setTransient`). */
        bool isTransient() const { return _bTransient == SW_TRUE; }
        /** @brief 오브젝트 상태 저장(`ObjectStateSerializer`)에 드는 컴포넌트면 true 입니다. 곧 사라질 것과 파생 컴포넌트는 빠진다. */
        bool isPartOfSavedState() const { return isPendingDestroy() == false && isTransient() == false; }
        /**
         * @brief 상태 코덱(`ComponentStateCodec`)이 준 바이트를 읽은 뒤 불립니다. 늦게 적용하는 컴포넌트(`DeferredStateRestore`)는 적용한 때입니다. @p bRestored 가 false 면 읽기를 거절해 지금 상태 그대로입니다.
         * @details 실린 값은 이미 읽혔다. 여기서는 상태에서 따라 나오는 것(핸들 · 모습 · 캐시)만 다시 세운다. 언리얼 `PostLoad`, 유니티 `OnAfterDeserialize` 자리다.
         */
        virtual void onStateApplied( bool /*bRestored*/ ) {}
        /** @brief 프로퍼티가 바뀌었을 때 불리는 콜백입니다. */
        virtual void onPropertyChanged( PropertyName propertyName );
        /**
         * @brief 시퀀서 · 트윈이 @p path 의 값을 읽습니다. 기본은 리플렉션 경로(`AnimatedPropertyUtil`)라 형식 등록만으로 붙고, 파라미터 · 위젯처럼 칸이 아닌 값을 가진 컴포넌트가 재정의합니다.
         */
        [[nodiscard]] virtual bool readAnimatedValue( string_view path, AnimatedValue& outValue ) const;
        /** @brief `readAnimatedValue` 의 짝입니다. 값이 바뀌었으면 `onPropertyChanged` 까지 알리고 true 입니다. 게임 스레드, 병렬 틱 밖에서 부릅니다. */
        virtual bool writeAnimatedValue( string_view path, const AnimatedValue& value );
        /**
         * @brief 상태(저장된 PROPERTY)를 읽어 이 컴포넌트를 채운 직후에 불립니다. 씬과 프리팹 로드, 되돌리기, 복제, 핫 리로드에서 불립니다(언리얼의 `PostLoad`,
         *        유니티의 `OnAfterDeserialize`).
         * @details 저장된 값을 에셋으로 바꾸는 곳이다(메시 id → 메시, 머티리얼 참조 → 머티리얼). 플레이 중이 아니어도(편집 중) 불린다.
         *          이 일을 `onBeginPlay` 에 두면 편집 중에 되돌리기나 프리팹 드래그로 다시 만든 메시가 그려지지 않는다.
         *          비동기 씬 로드에서는 워커 스레드에서 불릴 수 있으므로 공유 상태는 잠금을 지원하는 API 로만 만진다.
         */
        virtual void onPostLoad() {}
        // 남의 모듈 타입 객체(어빌리티 · 세트)를 든 컴포넌트는 모듈 내림을 가상 함수로 받지 않는다. 그 컴포넌트만 `onRegister` 에서
        // `ModuleRegistrationHostSubsystem::subscribeModulePhase( ModulePhase::Unloading, … )` 를 구독한다(`AbilitySystemComponent`). 모든 컴포넌트에 빈 가상 호출을 훑지 않는다.
        /**
         * @brief 씬 상태 해시(`GameObjectHash`)에 이 컴포넌트의 시뮬레이션 상태를 접습니다. 기본은 상태 역할 칸(`PROPERTY( RuntimeState )`, 기반부터)을 리플렉션으로 접습니다.
         * @details 두 프로세스가 같은 입력으로 같은 상태가 되었는지 견주는 값이라 게임플레이를 바꾸는 상태(트랜스폼 · 속도 · 난수 상태 · 남은 시간)만 넣는다.
         *          게임 스레드에서, 해시 이력이 켜진 틱에만 불린다(`-gv_stateHashHistory`). 칸을 손으로 나열하지 않으므로 새 상태 칸이 빠질 수 없다
         *          (`StateHashTest.EveryStateFieldChangesTheHash`). 재정의는 리플렉션 밖 상태(물리 바디의 속도처럼 칸이 아닌 값)를 더할 때만 두고, 부모 것을 먼저 부른다.
         *          접을 수 없는 형식의 상태 칸(맵 · 컴포넌트 핸들)은 선언 결함이라 이유와 함께 멈춘다 — 빼고 접으면 그 칸이 어긋나도 해시가 같다.
         */
        virtual void hashCombineState( Hasher& inoutBuilder ) const;
        /**
         * @brief 풀에 돌려줄 때 실행 중에 바뀐 상태(죽음 · 맞음 · 래그돌 · 절단 · 빙의처럼 사건이 바꾼 것)를 갓 스폰한 상태로 되돌립니다. 게임 스레드 · 틱 밖에서 부릅니다.
         * @details 기본은 `SpawnStateReset::Unsupported` 다 — 풀(`PrefabPool`)이 처음 만든 인스턴스의 계층 전부에 이 함수를 불러 하나라도 모르면 오류로 그 풀을 막는다.
         *          그래서 갓 스폰한 상태에서 불러도 아무것도 바뀌지 않아야 한다. 꺼낸 쪽이 매번 다시 정하는 값(배치 · `launch` 같은 시작 호출이 넣는 설정)은 되돌리지 않는다.
         *          남의 컴포넌트 상태를 바꾼 컴포넌트가 그것을 되돌린다(절단이 바꾼 몸 메시는 절단이, 래그돌이 끈 컨트롤러는 래그돌이). 재정의는 부모 것을 부르지 않는다.
         */
        [[nodiscard]] virtual SpawnStateReset resetToSpawnState() { return SpawnStateReset::Unsupported; }

        /** @brief 서브틱이 활성 상태이면 true 입니다(비트마스크로 O(1)). */
        bool isSubTickActive( uint32 subTickID ) const { return _subTicks.isActive( subTickID ); }

        /** @brief 컴포넌트를 켜거나 끕니다. */
        void setActive( bool bActive );
        /**
         * @brief 주 틱에 참여할지 설정합니다. 생성자에서 끄면(언리얼의 `bCanEverTick = false`) 끈 것이 이깁니다.
         * @details 기본값은 "`onTick` 을 오버라이드했는가" 이다(유니티는 `Update` 가 있으면 부른다). `GameObject::addComponent` 가
         *          `HasOnTickOverride_v` 로 판정하고, 오버라이드하지 않은 타입은 끈다. `Component` 와 `SceneComponent` 모두 같은 규칙이다.
         */
        void setCanEverTick( bool bCanEverTick );
        /**
         * @brief 컴포넌트의 이름을 설정합니다(기본은 타입 이름). 타입이 아닙니다. 상태와 함께 저장됩니다.
         * @details 오브젝트 안에서 컴포넌트를 가리키는 키(`ComponentStableKey`: 부착 대상, 프리팹 오버라이드, 에디터 선택 복원)가 이 이름으로
         *          만들어진다. 언리얼에서 컴포넌트 이름이 참조와 오버라이드의 키인 것과 같다. 이름이 없는 상태는 기본값(타입 이름)으로
         *          읽힌다. 타입은 만들 때 받은 `TypeInfo`(`_pTypeInfo`)이고 이름과 무관하다. 타입 이름이 필요하면 `getTypeName` 을 쓴다.
         * @note 풀 키도 아니다. 파괴할 때는 `_pPoolEntry` 로 돌아간다. 이름을 바꾸면 그 컴포넌트를 키로 가리키던 저장된 참조(다른 컴포넌트의 부착,
         *       프리팹 오버라이드)가 다음 로드에서 대상을 잃는다. 언리얼에서 컴포넌트 이름을 바꿀 때와 같다.
         */
        void setComponentName( const hashed_string& name ) { _componentName = name; }

        /** @brief 이 인스턴스의 컴포넌트 핸들을 반환합니다. */
        sw::ComponentHandle getHandle() const;

        /**
         * @brief 런타임 타입 리플렉션 정보(TypeInfo)입니다. 만들 때 받은 타입이며, 그 타입이 해제됐으면 nullptr 입니다.
         * @details 이름(`_componentName`)과는 무관하다. `setComponentName` 으로 이름을 바꿔도 타입은 그대로다. TypeInfo 의 주소는
         *          고정이므로(`TypeRegistry`) 포인터 하나만 보관하면 된다.
         */
        virtual const TypeInfo* getTypeInfo() const;
        /** @brief 타입 이름입니다(타입이 없으면 컴포넌트 이름). 복사, 붙여넣기, 프리셋, 타입 필터처럼 "무슨 타입인가"를 묻는 곳이 씁니다. */
        hashed_string getTypeName() const;
        /**
         * @brief 만들 때 받은 TypeInfo 가 살아 있으면 그것을, 아니면 가상 `getTypeInfo()` 의 결과를 반환합니다.
         * @details `TypeCastUtil::castTo` 의 핫패스다. 캐시에 적중하면 가상 호출 없이 포인터 하나와 원자 로드 하나로 끝난다. 테스트 목처럼
         *          `getTypeInfo()` 를 오버라이드하는 타입도 `addComponent<T>` 가 같은 `T::StaticType()` 을 넘기므로 결과가 같다.
         *          인라인이다 — 살아 있음은 `TypeInfo` 의 머리(`TypeCastHeader`)라 `TypeInfo.h` 없이 읽는다.
         */
        const TypeInfo* getCachedTypeInfo() const { return _pTypeInfo != nullptr && TypeCastHeader::of( _pTypeInfo ).isAlive() ? _pTypeInfo : getTypeInfo(); }
        /** @brief 소유자 GameObject 입니다. 컴포넌트보다 오래 삽니다. */
        GameObject& getOwner() const { return _owner; }
        /**
         * @brief 소유자가 든 매니저(읽기 · 틱 뒤 명령 버퍼)입니다. 씬 밖이면 nullptr 입니다(`GameObject::getManager`).
         * @details 언리얼 `UActorComponent::GetWorld` 자리다. 컴포넌트마다 `getOwner().getManager()` 를 다시 쓰지 않는다.
         */
        const GameObjectManager* findManager() const;
        /** @brief 소유자가 든 매니저(쓰기)입니다. 씬 밖이면 nullptr 입니다. 틱 디스패치 안에서 부르면 Debug 에서 멈춘다(`GameObject::getMutableManager`). */
        GameObjectManager* findMutableManager() const;
        /** @brief 소유자의 주 씬 컴포넌트(트랜스폼)입니다. 씬 컴포넌트가 없으면 nullptr 입니다(언리얼 `UActorComponent::GetOwner()->GetRootComponent()` 자리). */
        SceneComponent* findOwnerScene() const;
        /**
         * @brief @p derived 를 이 컴포넌트가 @p key 로 세운 파생으로 적고 파생 표시(`GameObject::setTransient`)를 겁니다. 파생을 적는 길은 이것 하나다(주인은 늘 이 컴포넌트).
         * @details 스냅숏은 파생을 싣지 않고 (주인, 열쇠)를 실행과 무관한 정체로 적어, 복원이 주인이 상태로 다시 세운 몸과 짝짓는다(`SpawnedChildRegistry`).
         *          풀에서 다시 꺼낸 것도 꺼낼 때마다 적는다. 틱 중(구조 변경 큐)에도 부른다. 소유자가 씬 밖이면 아무것도 하지 않는다.
         */
        void recordSpawnedChild( GameObject& derived, SpawnedChildKey key ) const;
        /** @brief 프리팹 @p prefabPath 를 파생으로 스폰하고 이 컴포넌트가 @p key 로 세운 것으로 적습니다(`recordSpawnedChild`). 씬 · 에셋 매니저가 없거나 스폰이 지면 nullptr 입니다. */
        GameObject* spawnChild( string_view prefabPath, SpawnedChildKey key, const utf8* pInstanceName = nullptr ) const;
        /** @brief 소유자 GameObject 의 이름입니다. 로그 · 진단이 "어느 오브젝트" 를 적을 때 씁니다. */
        hashed_string getOwnerName() const;
        /** @brief 소유자 GameObject 의 id 입니다. 물리 바디의 userData 로 "어느 오브젝트의 몸" 인지 적습니다. */
        uint64 getOwnerObjectID() const;
        /**
         * @brief 자기 활성 비트와 소유 오브젝트의 계층 활성(`GameObject::isActiveInHierarchy`)이 모두 켜졌으면 true 입니다(유니티 `Behaviour.isActiveAndEnabled`).
         * @details 오브젝트와 컴포넌트가 같은 두 이름(`isActiveSelf` · `isActiveInHierarchy`)으로 자기 비트와 계층 활성을 가른다.
         *          파생 컴포넌트가 `isActive` 를 다른 뜻(넷 세션의 연결 여부)으로 두어도 이 함수를 가리지 않는다.
         */
        bool isActiveInHierarchy() const;
        /** @brief 자기 활성 비트만 봅니다(유니티 `Behaviour.enabled`). 소유자 활성을 이미 확인한 곳(오브젝트 단위 틱 디스패치)에서 씁니다. */
        bool isActiveSelf() const { return _bActive.load( std::memory_order_relaxed ); }
        /** @brief 주 틱의 그룹(`kTickGroup`)입니다. 붙을 때 정해지고 바뀌지 않습니다. */
        TickGroup getTickGroup() const { return static_cast<TickGroup>( _tickGroup ); }
        /** @brief 주 틱의 주기(`kTickInterval`)입니다. 붙을 때 정해지고 바뀌지 않습니다. */
        Duration getTickInterval() const { return _tickInterval; }
        /** @brief 주 틱에 참여하면 true 입니다. */
        bool canEverTick() const { return _bCanEverTick == SW_TRUE; }
        /**
         * @brief 씬 컴포넌트(트랜스폼을 가진 것)인지 리플렉션 없이 답합니다.
         * @details `TypeCastUtil::castTo<SceneComponent>` 는 가상 호출 하나, 캐시 조회 둘, 조상 테이블 비교로 이루어져 약 8 ns 가 든다. 워커 14개가
         *          건마다 이것을 부르자 배치 트랜스폼 쓰기가 세터보다 느려졌다(체인을 따라가던 때 8000건에 2.1 ms).
         *          생성자에서 세우는 비트 하나로 판정한다.
         */
        bool isSceneComponent() const { return _bIsSceneComponent == SW_TRUE; }

        /** @brief 컴포넌트 고유 ID 를 반환합니다. 붙을 때(`GameObject::attachCreatedComponent`) 매니저의 번호 공간(`ObjectIDAllocatorSubsystem`, 엔진 범위)이 준다. 붙기 전에는 0 입니다. */
        uint64 getComponentID() const { return _componentID; }

        /** @brief 삭제 예정인지 확인합니다. */
        bool isPendingDestroy() const { return _bIsPendingDestroy.load( std::memory_order_acquire ); }
        /** @brief 컴포넌트 이름(해시)을 반환합니다. */
        hashed_string getComponentName() const { return _componentName; }
        /** @brief 저장된 고정 지역 id 입니다. 0 이면 아직 굳히지 않았다 — 키 · 세이브가 쓰는 값은 `ComponentStableKey::getLocalID` 다. 에디터 붙여넣기 · HLOD 쿠커가 원값을 읽어 공개로 둔다. */
        uint64 getStoredLocalID() const { return _localID; }

        // 틱 · 수명 훅(`onBeginPlay` · `onEndPlay` · `onTick` · `onSubTick` · `onWorldOriginShifted`)은 파생형으로 밖에서 직접 부르는 길이 있어(틱 일괄 함수 · 단위 테스트) 모든 파생이 public 으로 재정의한다.
        // 등록 · 계층 훅(`onRegister` · `onUnregister` · `onOwnerActiveInHierarchyChanged` · `getRegistryChannel`)은 엔진만 부르므로 protected 로 둔다(언리얼 `UActorComponent::OnRegister` 와 같다).
        // 이 가시성이 기반과 파생에서 같아야 한다(clang-tidy `misc-override-with-different-visibility`).
        // 형식을 모르는 디스패치(틱 스케줄러 · 가상 일괄 함수)는 `ReflectAccess<ComponentTickAccessTag>` 를 지난다.
        /**
         * @brief 게임플레이가 시작될 때 불리는 초기화 콜백입니다. 인스턴스마다 정확히 한 번 불리며 `onEndPlay` 와 짝을 이룹니다.
         * @details 월드가 플레이 중이면(에디터 Play, 에디터 없는 App, Shipping 모두 `SceneSubsystem::setScenePlaying` 으로 판정한다) 활성 씬의 컴포넌트는
         *          플레이가 시작될 때 불리고, 플레이 중에 붙은 컴포넌트는 다음 틱 단계에서 불린다. 붙인 직후에 설정한 필드와 상태 로드가 채운
         *          PROPERTY 를 볼 수 있다. 활성 여부와 무관하게 불린다(언리얼과 같다). 되돌리기나 핫 리로드로 다시 만든 인스턴스는 새 인스턴스이므로
         *          다시 불린다. 런타임에만 있는 상태는 여기서 만든다. 부르는 길은 `dispatchBeginPlay` 하나다.
         *          스폰 전용 초기화(시작 자리 · 시작 각도 · 체력 가득)는 초기화 뒤 코덱 상태를 열고(`DeferredStateRestore::open`) 결과가 `Fresh` 일 때만 한다.
         *          스냅숏 · 리플레이 키 · 셀 다시 짓기는 코덱 상태를 시작 전에 넣으므로, 받은 인스턴스는 연 값이 곧 그 값이다(언리얼 리플레이가 BeginPlay 뒤 스트림 상태를 넣는 차례).
         */
        virtual void onBeginPlay();
        /** @brief 게임플레이가 끝날 때(플레이 종료, 컴포넌트 해체) 불리는 정리 콜백입니다. `onBeginPlay` 가 불린 인스턴스에만 한 번 불립니다. */
        virtual void onEndPlay();
        /**
         * @brief 프레임마다 불리는 주 업데이트 콜백입니다. @p context 가 시간 · 읽기 전용 씬(`getManager`) · 자기 오브젝트(`getSelf`) · 틱 뒤 큐(`deferPostTick`)를 엽니다.
         * @details 남의 오브젝트 쓰기 · 구조 변경은 `context.deferPostTick` 로 보낸다(`TickContext.h`, `docs/agents/Gameplay.md`).
         */
        virtual void onTick( TickContext& context );
        /** @brief 프레임마다 서브틱별로 불리는 보조 업데이트 콜백입니다. */
        virtual void onSubTick( uint32 subTickID, TickContext& context );
        /**
         * @brief 월드 원점이 옮겨졌습니다 — 오브젝트 트랜스폼 밖에 든 로컬 월드 자리(지난 프레임 자리 · 날아가는 탄 · 카메라 포즈)를 @p delta 만큼 옮깁니다(게임 스레드 · 틱 밖, `Scene::shiftWorldOrigin`).
         * @details 저장하는 자리와 데이터가 적은 자리는 절대로 두고 쓸 때 `WorldOrigin` 으로 옮긴다 — 뜬 때와 되돌릴 때의 원점이 다를 수 있다. 언리얼 `UActorComponent::ApplyWorldOffset` 자리다.
         */
        virtual void onWorldOriginShifted( const float3& /*delta*/ ) {}
        /**
         * @brief @p traveler 가 링크를 넘었습니다(`GameObjectManager::traverseLink`, 게임 스레드 · 틱 밖). 자리 · 회전은 이미 옮겼고, 트랜스폼 밖에 든 속도 · 시선 · 경로를 @p link 로 옮깁니다.
         * @details 모든 컴포넌트가 받으므로 자기 일인지 @p traveler 로 가린다(카메라처럼 다른 오브젝트가 대상을 따라가는 것도 있다).
         */
        virtual void onLinkTraversed( const GameObject& /*traveler*/, const SceneLinkTransform& /*link*/ ) {}

        /** @brief `TickGroup` 이 유효한 값(`Count` 앞)이면 true 입니다. 정수에서 캐스트한 값은 범위를 넘을 수 있습니다. 끝 표식에 묶어 그룹을 더해도 판정이 따라간다(언리얼 TG_MAX). */
        static constexpr bool isValidTickGroup( TickGroup group )
        {
            return static_cast<uint32>( group ) < static_cast<uint32>( TickGroup::Count );
        }

    protected:
        /**
         * @brief 소유 GameObject 에 붙은 직후 불립니다. 형식이 표시한 씬 레지스트리 목록(`SW_REGISTERED_COMPONENT`)과 내보낸 인터페이스 칸에는 이미 올라 있다.
         * @details 컴포넌트가 어느 레지스트리에 들어가야 하는지는 컴포넌트 자신이 안다. GameObject 가 `TypeCastUtil::castTo` 로
         *          타입을 골라 대신 등록해 주면, 레지스트리가 하나 늘 때마다 GameObject 를 고쳐야 하고
         *          GameObject 가 MeshComponent 같은 하위 타입을 알게 된다.
         * @param manager 자기가 속한 매니저. 필요한 것(레지스트리, 물리 월드 등)을 여기서 꺼내 보관한다.
         *        쓸 때마다 소유자를 거슬러 올라가 찾지 않는다. 소유자와의 연결이 이미 끊긴
         *        파괴 시점에는 그 조회가 엉뚱한 씬을 가리키기 때문이다.
         */
        virtual void onRegister( GameObjectManager& /*manager*/ ) {}
        /**
         * @brief 소유 GameObject 에서 떨어지기 직전에 불립니다. 등록(`onRegister`) 한 번마다 정확히 한 번 불립니다.
         * @details 해체는 `GameObjectManager::destroyComponentInstance` 하나를 거치므로 구현이 멱등일 필요는 없다.
         */
        virtual void onUnregister( GameObjectManager& /*manager*/ ) {}
        /** @brief 씬 레지스트리 목록 안의 칸입니다(`ComponentRegistry::getAll<T>( 칸 )`). 등록된 동안 바뀌지 않아야 한다 — 한 목록을 종류로 나누는 형식(빛)만 재정의한다. */
        virtual uint32 getRegistryChannel() const { return 0; }
        /**
         * @brief 소유 GameObject 의 계층 활성(`isActiveInHierarchy`)이 바뀐 직후 불립니다. 값이 그대로면 불리지 않습니다.
         * @details 계층 활성에 따라 무언가를 켜고 끄는 컴포넌트가 쓴다. 예를 들어 렌더 프리미티브는 자기 슬롯을 더티로 표시한다.
         */
        virtual void onOwnerActiveInHierarchyChanged() {}
        /** @brief 컴포넌트가 파괴될 때 불리는 콜백입니다. */
        virtual void onDestroy();
        /** @brief 이 컴포넌트의 `onPostLoad` 가 아직 오지 않았고 곧 온다면 true 입니다. `onRegister` 가 같은 빌드를 두 번 하지 않게 본다. */
        bool isPostLoadPending() const { return _bPostLoadPending == SW_TRUE; }
        // 서브틱은 자기 틱의 갈래다 — 등록 · 해제는 그 컴포넌트 안에서만 한다(언리얼 `FTickFunction` 을 컴포넌트가 제 멤버로 들고 등록하는 자리).
        /**
         * @brief 서브틱을 등록합니다(TickGroup, Phase, Priority 를 지정).
         * @param interval 주기(초)입니다. 0 이면 매 프레임, 음수나 NaN 이면 오류를 남기고 등록하지 않습니다. 차례의 셈은 주 틱의 주기(`kTickInterval`)와 같습니다.
         * @details 우선순위는 한 단계 안에서의 순서(0..`kMaxTickPriority`)이고, 넘으면 상한으로 제한한다(경고). 그룹이 유효하지 않으면 등록하지 않고 빈 핸들을 반환한다.
         *
         *          서브틱 표(`_subTicks`)를 바꾸는 네 함수(등록, 해제, 선행 조건, 활성)는 틱 중이면 변경을 틱 직후로 미룬다(구조 변경 큐이며,
         *          부른 순서대로 처리하므로 이어서 부른 선행 조건 추가도 등록 뒤에 실행된다). 목록은 이 컴포넌트를 틱하는 워커가 읽는데(64 번부터의 활성 여부,
         *          자기 틱 안의 등록과 해제), 다른 오브젝트의 틱이 목록을 늘리면 벡터가 다시 할당되어 그 워커가 해제된 메모리를 읽는다. 두 워커가 같은 컴포넌트에
         *          등록하면 `push_back` 이 겹친다(형제 함수인 `setCanEverTick` 도 같은 이유로 미룬다). 미루더라도 핸들은 바로 반환한다.
         *          실행 여부(서브틱 1~63 은 원자 마스크, 64 번부터는 `SubTickRecord::_bRunnable`)는 틱 중에 바꿀 수 있도록 원자값이다. 해제하거나 끄면 이 값을 바로
         *          내려서, 이번 틱의 남은 항목이 곧바로 건너뛴다.
         *
         *          @p thread 가 `SubTickThread::GameThread` 면 디스패치가 `onSubTick` 을 부르지 않고 그 호출을 틱 뒤 큐에 넣는다(`TickBatchUtil::tickOnGameThread`).
         *          그룹 · 단계 · 선행 조건 · 주기는 그대로 차례를 정하고(큐의 순서 키가 디스패치 순번이다), 돌 때는 틱 밖이라 `findMutableManager` 로 남을 바꾸고 지울 수 있다.
         */
        FUNCTION( TestCallable )
        SubTickHandle registerSubTick( TickGroup group, uint32 subTickID, TickPhase phase = TickPhase::Normal, uint8 priority = 0, Duration interval = Duration::zero(),
                                       SubTickThread thread = SubTickThread::AnyThread );
        /** @brief 서브틱 하나의 등록을 해제합니다. 있었으면 true 입니다. 틱 중이면 마스크만 바로 내리고 목록은 틱 직후로 미루며, 이때도 true(접수됨)를 반환합니다. */
        FUNCTION( TestCallable )
        bool unregisterSubTick( uint32 subTickID );

        /** @brief `setActive` 가 `onPropertyChanged` 로 알리는 프로퍼티 이름(`_bActive`)입니다. 파생 컴포넌트가 "켜고 끄기만 바뀌었다" 를 가를 때 이것과 견줍니다. */
        static const PropertyName& getActivePropertyName();
        /** @brief 상태 복원이 읽고 아직 입히지 않은 이 컴포넌트의 열쇠 @p key 몸 상태가 있으면 true 입니다. 다시 세우는 쪽이 저장 때 그 몸이 있었는지 묻는다. */
        [[nodiscard]] bool hasRestoredDerivedState( SpawnedChildKey key ) const;
        // 선행 조건 걸기는 공개다 — 무엇이 무엇 뒤에 도는지는 게임 코드가 정한다(언리얼 `AddTickPrerequisiteComponent` 도 공개). 실패는 버리지 않는다(`[[nodiscard]]`).
        /**
         * @brief 틱 @p tickID(`kMainTickID` 면 주 틱 `onTick`, 아니면 서브틱)에 선행 조건을 추가합니다. prerequisiteHandle 이 먼저 실행되어야 합니다.
         * @param type 순서만(`OrderOnly`, 태스크 간선) 또는 선행이 쓴 트랜스폼을 읽음(`ReadsWrites`, 레벨 장벽 · 적용). 같은 핸들을 다시 걸면 종류만 바꾼다.
         * @details 주 틱과 서브틱은 id 하나로 가른다(언리얼도 `FTickFunction` 마다 `AddPrerequisite` 하나다). 선행 조건이 뒤쪽 그룹에 있으면 이 틱이 그 그룹으로 옮겨 가서 돈다
         *          (언리얼의 `ActualStartTickGroup`). 체인을 따라 옮긴다. 선행 조건이 있는 틱만 별도 스테이지로 가고, 이 컴포넌트의 다른 틱과 체인 밖 오브젝트는 기본 경로 그대로 돈다.
         *          `ReadsWrites` 면 앞에서 실행된 선행 조건이 쓴 트랜스폼이 이 틱이 실행되기 전에 적용되어 같은 프레임에 보인다. `OrderOnly` 는 적용을 기다리지 않는다.
         *          주 틱이 꺼져 있으면(`canEverTick`) 순서를 만들지 않는다.
         *          등록하지 않은 서브틱과 `_objectID` 가 0 인 핸들은 받지 않는다(false). 틱 중이면 인자만 검사하고 틱 직후로 미루며, 이때는 true(접수됨)를 반환한다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool addTickPrerequisite( uint32 tickID, const SubTickHandle& prerequisiteHandle, TickPrerequisiteType type ) { return addPrerequisite( tickID, prerequisiteHandle, type ); }
        /** @brief 틱 @p tickID 의 선행 조건 하나를 제거합니다. 있었으면 true 입니다. 틱 중이면 틱 직후로 미루며 true(접수됨)를 반환합니다. 대상이 바뀌어 선행 조건을 다시 등록할 때 씁니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        bool removeTickPrerequisite( uint32 tickID, const SubTickHandle& prerequisiteHandle ) { return removePrerequisite( tickID, prerequisiteHandle ); }
        /**
         * @brief 이 컴포넌트의 주 틱(`onTick`)을 가리키는 핸들입니다. 다른 컴포넌트의 선행 조건(`addTickPrerequisite`)으로 등록할 때 씁니다.
         * @details 오브젝트에 붙은 뒤에 얻어야 한다(소유 오브젝트 id 가 핸들에 들어간다). 그 컴포넌트가 틱하지 않거나 꺼져 있으면 순서를 만들지 않는다.
         */
        FUNCTION( TestCallable )
        SubTickHandle getTickHandle() const { return makeTickHandle( kMainTickID ); }

    private:
        // 아래는 저장소 · 매니저 · 틱 레지스트리 · 직렬화가 고치는 장부다. 밖에서 고치면 짝이 어긋난다(표시만 하고 파괴 목록에 넣지 않으면 컴포넌트가 사라지지 않는다).
        // 언리얼 `UActorComponent` 도 `RegisterComponent` 의 안쪽(`ExecuteRegisterEvents`)과 소유자 연결은 private 이다.
        /** @brief 버킷 위치(`_poolEntrySlot`)의 "버킷에 없음" 값입니다. */
        static constexpr uint32 kNotInPoolEntry = 0xFFFFFFFFu;

        /**
         * @brief 아직 시작하지 않았으면 `onBeginPlay` 를 부르고 "시작됨"으로 기록합니다. 삭제 대기 중이면 부르지 않습니다.
         * @details 게임 스레드에서, 병렬 틱 밖에서만 부른다. "시작됨" 비트가 틱 워커가 읽는 비트(`_bCanEverTick`)와 같은 바이트에 있기 때문이다.
         */
        void dispatchBeginPlay();
        /** @brief 시작했으면 `onEndPlay` 를 부르고 "시작됨"을 지웁니다. 시작한 적이 없으면 아무것도 하지 않습니다. */
        void dispatchEndPlay();
        /**
         * @brief 아직 등록하지 않았으면 `onRegister` 를 부르고 "등록됨" 으로 기록합니다(게임 스레드). 매니저(`GameObjectManager::registerComponent`)가 부른다.
         * @details 씬을 짓는 배치(`Scene::instantiate`) 안에서는 매니저가 배치 끝까지 미룬다 — 비동기 로드는 씬을 받는 게임 스레드까지(언리얼: 로딩 스레드는
         *          직렬화만, `OnRegister` · `PostLoad` 는 게임 스레드). 훅은 늘 게임 스레드에서 돈다.
         */
        void dispatchRegister( GameObjectManager& manager );
        /** @brief 등록했으면 씬 레지스트리 목록에서 내린 뒤 `onUnregister` 를 부르고 "등록됨" 을 지웁니다. 등록하기 전에 해체되면(미룬 등록을 받기 전에 씬을 버림) 아무것도 하지 않습니다. */
        void dispatchUnregister( GameObjectManager& manager );
        /**
         * @brief 저장된 상태를 읽었고 `onPostLoad` 가 같은 배치 끝에 올 것이라 기록합니다. 매니저(`GameObjectManager::postLoadComponent`)만 부른다.
         * @details 씬을 짓는 배치는 등록을 모두 마친 뒤 로드 뒤 처리를 부른다. 그 사이의 `onRegister` 는 이 표시를 보고 무거운 리소스 빌드를 `onPostLoad` 에 맡긴다
         *          (언리얼은 `PostLoad` 가 `OnRegister` 보다 먼저라 렌더 상태를 한 번 짓는다 — 여기는 `onPostLoad` 가 같은 배치의 등록을 봐야 해서 순서가 반대다).
         */
        void markPostLoadPending() { _bPostLoadPending = SW_TRUE; }
        /** @brief 로드 뒤 표시를 지우고 `onPostLoad` 를 부릅니다(게임 스레드). 매니저와 상태 묶음(`ObjectStateBatch`)이 부른다. */
        void dispatchPostLoad();
        /**
         * @brief 이 컴포넌트가 (형식 사슬로) 내보내는 리플렉션 인터페이스 @p pInterface 의 포트 주소입니다(`PROPERTY( Interface = I )`). 내보내지 않으면 nullptr 입니다.
         * @details 형식의 합친 인터페이스 표(`TypeInfo::getInterfaces`)에서 오프셋 하나를 찾는다 — 사슬 걷기가 없다. 형식이 있는 찾기는
         *          `GameObject::findInterface<I>()` · `ComponentRegistry::getAllInterfaces<I>()` 다(이 함수는 그 둘의 바탕이라 형식을 지운 `void*`).
         */
        void* findInterfacePort( const TypeInfo* pInterface ) const;
        /** @brief 삭제 예정(묘비) 표시를 합니다. */
        void markPendingDestroy() { (void)tryMarkPendingDestroy(); } // 이미 표시돼 있어도 된다
        /**
         * @brief 삭제 예정 표시를 이 호출이 처음으로 했는지 반환합니다.
         * @details `isPendingDestroy()` 로 확인한 뒤 `markPendingDestroy()` 를 부르는 두 단계는 원자적이지
         *          않다. 두 스레드가 그 사이를 동시에 통과하면 파괴 목록에 같은 포인터가 두 번
         *          들어가고, 풀이 같은 블록을 두 번 반납한다. `onTick` 은 병렬로 실행되므로
         *          (총알 둘이 같은 적을 같은 프레임에 맞히는 경우처럼) 흔히 일어난다. 없애는 쪽은 반드시
         *          이 함수가 `true` 를 반환한 스레드 하나만 진행해야 한다. 파괴(`GameObjectRegistry::destroyComponent`)가 부른다.
         */
        [[nodiscard]] bool tryMarkPendingDestroy() { return _bIsPendingDestroy.exchange( true, std::memory_order_acq_rel ) == false; }
        /**
         * @brief 여러 프레임에 나눠 짓는 스트리밍 셀에 들어 아직 드러나지 않았으면 true 입니다(`GameObjectRegistry::stageGameObjects` 만 바꾼다).
         * @details 틱 항목 · 시작(onBeginPlay) · 타입별 순회가 건너뛴다. 등록(onRegister)은 셀을 지은 쪽이 다 지은 뒤에 부른다 — 언리얼 레벨의 AddToWorld 가 끝나 보이게 되기 전과 같다.
         */
        bool isStaged() const { return _bStaged == SW_TRUE; }
        /** @brief 틱에 참여할 일이 있으면 true 입니다. 주 틱이 켜졌거나 서브틱이 하나라도 등록되어 있을 때이며, 소유 오브젝트의 틱 항목을 다시 만들지 정하는 기준입니다. */
        FUNCTION( TestCallable )
        bool hasTickJobs() const { return canEverTick() || _subTicks.hasSubTicks(); }
        /**
         * @brief 틱 하나(@p subTickID, 0 이면 주 틱)의 선행 조건 목록입니다. 그 틱이 없거나 주 틱에 선행 조건을 건 적이 없으면 nullptr 입니다.
         * @details 틱 레지스트리가 항목의 선행 조건을 찾을 때 쓴다. 틱 중에는 목록 모양이 얼어 있다(구조 변경은 미룬다).
         */
        FUNCTION( TestCallable )
        const vector<SubTickPrerequisite>* findTickPrerequisites( uint32 subTickID ) const { return _subTicks.findPrerequisites( subTickID ); }
        /** @brief 등록된 서브틱마다 @p func( const SubTickRecord& ) 를 부릅니다. 주 틱 선행 조건 칸(id 0)은 틱 항목이 아니라서 건너뜁니다. */
        template <typename TFunc>
        void forEachSubTick( TFunc&& func ) const
        {
            _subTicks.forEach( std::forward<TFunc>( func ) );
        }
        /** @brief 서브틱 @p subTickID 가 게임 스레드 서브틱(`SubTickThread::GameThread`)이면 true 입니다. 목록을 훑으므로 항목을 지을 때와 칸 길에서만 묻는다. */
        bool isGameThreadSubTick( uint32 subTickID ) const { return _subTicks.isGameThread( subTickID ); }
        /** @brief 틱 @p subTickID(0 이면 주 틱)에 선행 조건을 겁니다. 틱 중이면 인자만 검사하고 틱 직후로 미룬다. */
        bool addPrerequisite( uint32 subTickID, const SubTickHandle& prerequisiteHandle, TickPrerequisiteType type );
        /** @brief 틱 @p subTickID(0 이면 주 틱)의 선행 조건 하나를 뺍니다. 틱 중이면 틱 직후로 미룬다. */
        bool removePrerequisite( uint32 subTickID, const SubTickHandle& prerequisiteHandle );
        /** @brief 이 컴포넌트의 틱 하나(@p subTickID, 0 이면 주 틱)를 가리키는 핸들을 만듭니다. 소유 오브젝트 id 를 함께 담습니다. */
        SubTickHandle makeTickHandle( uint32 subTickID ) const;
        /**
         * @brief 소유 매니저가 구조 변경을 막고 있으면(컴포넌트 틱 중) @p func 를 틱 직후 구조 변경 큐로 미루고 true 를 반환합니다. 아니면 false 입니다.
         * @details 핸들로 다시 찾으므로 그 사이에 파괴돼도 안전하다. 틱 설정(그룹, 틱 여부, 서브틱)이 `GameObject` 의 setName, addTag 와 같은 규칙을 따른다.
         */
        bool deferIfStructureFrozen( Delegate<void( Component& )> func );
        /** @brief 소유자의 틱 항목을 다시 만들게 표시합니다(틱 그룹 · 서브틱 · 선행 조건이 바뀐 뒤). */
        void markOwnerTickOrderDirty() const;
        /** @brief 소유자가 든 매니저입니다(없으면 nullptr). 틱 중의 구조 변경 큐 · 스폰 장부가 부르므로 `getMutableManager` 의 틱 단언을 지나지 않습니다. */
        GameObjectManager* findOwnerManagerUnchecked() const;
        // 붙는 순간의 장부(트랜스폼 계층 · 매니저 연결)는 씬 컴포넌트만 쓴다 — 가상 함수가 아니라 `_bIsSceneComponent` 를 보고 `SceneComponent::linkToManager` 를 바로 부른다.

    protected:
        GameObject& _owner; ///< 소유자 GameObject
        PROPERTY( NoSave )
        uint64 _componentID; ///< 컴포넌트 고유 일련번호
        /** @brief 이름입니다(기본은 타입 이름). 저장되며 컴포넌트 키(`ComponentStableKey`)가 이 이름으로 만들어집니다. 타입이 아닙니다. 타입은 `getTypeName` 을 씁니다. */
        PROPERTY( Inspector = Hidden )
        hashed_string _componentName{};
        /**
         * @brief 오브젝트 안에서 이 컴포넌트를 가리키는 고정 지역 id 입니다(감사 A-2). 저장되고, 형제를 지우거나 끼우거나 순서를 바꿔도 그대로다.
         * @details 유니티 fileID · 언리얼 SCS 노드의 변수 GUID 자리다. 덮어쓰기 · 부착 대상 · 세이브 핸들의 키(`ComponentStableKey`)가 이 값이다.
         *          0 은 "아직 정하지 않음"(코드가 막 붙인 컴포넌트)이고 그동안의 값은 이름과 순번에서 정해진다 — 형제 구조를 바꾸기 전에 굳힌다(`ComponentStableKey::freezeLocalIDs`).
         */
        PROPERTY( Inspector = Hidden )
        uint64          _localID{ 0 };
        const TypeInfo* _pTypeInfo; ///< 만들 때 받은 타입이다. `GameObject::attachCreatedComponent` 가 한 번 기록하며, 공개 전이라 원자값이 아니다
        /**
         * @brief 이 인스턴스를 내준 타입 항목(풀과 버킷, `ComponentPoolEntry`)입니다. 힙에서 왔으면 nullptr 입니다. 생성할 때 한 번 기록하고 파괴할 때 읽습니다.
         * @details 파괴할 때 타입 이름으로 풀을 다시 찾으면 안 된다. 이름이 바뀌었거나(`setComponentName`) 그 타입이 그새 해제되었으면
         *          풀을 찾지 못해 풀 블록을 힙으로 반납하고, Shipping 에서 힙이 깨진다(0xc0000374. Debug 와 ASan 은 조용하다).
         *          같은 항목이 매니저의 타입별 목록(버킷)이라, 해체가 여기서 자기 자리(`_poolEntrySlot`)를 뺀다.
         */
        ComponentPoolEntry* _pPoolEntry;

        /**
         * @brief 컴포넌트 자기 활성 비트입니다. 저장됩니다(PROPERTY).
         * @details 스냅샷이 이 값을 실어야 끈 컴포넌트가 Stop, 되돌리기, 씬 다시 열기 뒤에도 꺼진 채로 남고 토글이 되돌리기 기록에 남는다.
         *          인스펙터는 컴포넌트 머리의 체크박스로 그린다.
         */
        PROPERTY( Inspector = Hidden )
        reflected_atomic<bool> _bActive{ SW_TRUE };
        PROPERTY( NoSave )
        atomic<bool> _bIsPendingDestroy; ///< 삭제 예정 표시
        PROPERTY( NoSave )
        TickGroup _tickGroup; ///< 주 틱의 그룹이다. 붙을 때 형식의 `kTickGroup` 을 한 번 적는다(`GameObject::addComponentWithLocalID`)
        PROPERTY( NoSave )
        uint8 _bCanEverTick : 1;
        PROPERTY( NoSave )
        uint8 _bIsSceneComponent : 1; ///< SceneComponent 생성자가 세운다
        PROPERTY( NoSave )
        uint8 _bHasBegunPlay : 1; ///< onBeginPlay 가 불렸고 onEndPlay 는 아직 불리지 않았다. `dispatchBeginPlay` 와 `dispatchEndPlay` 만 바꾼다
        PROPERTY( NoSave )
        uint8 _bRegistered : 1; ///< onRegister 가 불렸고 onUnregister 는 아직 불리지 않았다. `dispatchRegister` 와 `dispatchUnregister` 만 바꾼다
        PROPERTY( NoSave )
        uint8 _bPostLoadPending : 1; ///< 상태를 읽었고 `onPostLoad` 가 배치 끝에 온다. `markPostLoadPending` 과 `dispatchPostLoad` 만 바꾼다
        PROPERTY( NoSave )
        uint8 _bStaged : 1; ///< 나눠 짓는 셀에 들어 아직 드러나지 않았다. 저장소 잠금 아래에서 `stageGameObjects` · `releaseStagedGameObjects` 만 바꾼다
        PROPERTY( NoSave )
        uint8 _bTransient : 1; ///< 실행 중에 붙은 파생 컴포넌트다 — 저장 · 상태 해시가 건너뛴다(`setTransient`)
        /**
         * @brief `_pPoolEntry` 의 버킷 안 위치입니다. 버킷에 없으면 `kNotInPoolEntry` 입니다. 제거를 O(1) 로 하려고 둡니다.
         * @details 플래그(4 B) 뒤, `_subTicks` 앞의 정렬 패딩에 들어간다. 앞쪽으로 옮기면 객체가 커진다. 저장소의 `_mutex` 아래에서만 바뀐다.
         */
        PROPERTY( NoSave )
        uint32 _poolEntrySlot;
        PROPERTY( NoSave )
        SubTickTable _subTicks; ///< 서브틱 · 틱 선행 조건 · 실행 마스크
        PROPERTY( NoSave )
        Duration _tickInterval; ///< 주 틱의 주기다. 붙을 때 형식의 `kTickInterval` 을 한 번 적는다(`GameObject::addComponentWithLocalID`)

    public:
        /// @brief 저작 글의 칸 이름입니다(`GameObject::kNameKey` 와 같은 쓰임).
        static constexpr const utf8* kComponentNameKey = SW_PROPERTY_NAME_TEXT( Component, _componentName );
        static constexpr const utf8* kLocalIDKey       = SW_PROPERTY_NAME_TEXT( Component, _localID );
        static constexpr const utf8* kActiveKey        = SW_PROPERTY_NAME_TEXT( Component, _bActive );
    };

    /** @brief 컴포넌트의 틱 재정의를 묻는 통로의 태그입니다(`ReflectAccess<ComponentTickAccessTag>`). */
    struct ComponentTickAccessTag;

    /**
     * @brief 틱 재정의 판정과 틱 디스패치의 통로 — `REFLECT_BODY()` 가 친구로 여는 자리라 protected · private 멤버도 본다.
     * @details 예전 트레이트는 바깥(친구가 아닌) 부분 특수화에서 `&T::onTick` 을 물어 protected · private 재정의에서 하드 오류였다(SFINAE 가 아니라 기반 절에서 터졌다).
     *          멤버 포인터의 클래스 형식이 `Component` 면 아무도 재정의하지 않은 것이다. 중간 기반의 private 재정의처럼 이름이 닿지 않으면 재정의한 것으로 친다(생성자의 값을 그대로 둔다).
     *          틱 스케줄러 · 레지스트리의 TU 지역 도우미(익명 이름공간)는 친구로 적을 수 없어서 protected 훅 · private 장부를 이 통로로 부른다.
     */
    template <>
    struct ReflectAccess<ComponentTickAccessTag>
    {
        /** @brief 형식을 모르는 컴포넌트의 주 틱을 가상 호출로 부릅니다(틱 스케줄러 · 가상 일괄 함수). */
        static void tick( Component& comp, TickContext& context ) { comp.onTick( context ); }
        /** @brief 형식을 모르는 컴포넌트의 서브틱 @p subTickID 를 가상 호출로 부릅니다. */
        static void subTick( Component& comp, uint32 subTickID, TickContext& context ) { comp.onSubTick( subTickID, context ); }
        /** @brief 틱 하나의 선행 조건 목록입니다(`Component::findTickPrerequisites`). 틱 레지스트리가 스테이지를 지을 때 읽는다. */
        static const vector<SubTickPrerequisite>* findTickPrerequisites( const Component& comp, uint32 subTickID ) { return comp.findTickPrerequisites( subTickID ); }
        /** @brief 서브틱이 게임 스레드 서브틱인지입니다(`Component::isGameThreadSubTick`). 틱 레지스트리 · 스케줄러가 항목의 일괄 함수를 고를 때 읽는다. */
        static bool isGameThreadSubTick( const Component& comp, uint32 subTickID ) { return comp.isGameThreadSubTick( subTickID ); }

        template <typename T>
        static constexpr bool hasOnTickOverride() noexcept
        {
            return hasOnTickOverrideImpl<T>( 0 );
        }
        template <typename T>
        static constexpr bool hasOnSubTickOverride() noexcept
        {
            return hasOnSubTickOverrideImpl<T>( 0 );
        }

    private:
        template <typename T>
        static constexpr auto hasOnTickOverrideImpl( int ) noexcept -> decltype( &T::onTick, bool() )
        {
            return std::is_same_v<decltype( &T::onTick ), void ( Component::* )( TickContext& )> == false;
        }
        /** @brief `onTick` 이름을 못 쓰는 형식의 갈래입니다. `0` 은 `int` 갈래에 먼저 맞고, 그 갈래가 빠지면 `int64` 로 넓혀 여기로 온다. */
        template <typename T>
        static constexpr bool hasOnTickOverrideImpl( int64 ) noexcept
        {
            return true;
        }
        template <typename T>
        static constexpr auto hasOnSubTickOverrideImpl( int ) noexcept -> decltype( &T::onSubTick, bool() )
        {
            return std::is_same_v<decltype( &T::onSubTick ), void ( Component::* )( uint32, TickContext& )> == false;
        }
        template <typename T>
        static constexpr bool hasOnSubTickOverrideImpl( int64 ) noexcept
        {
            return true;
        }
    };

    /** @brief 타입 T(또는 그 조상 중 `Component` 가 아닌 것)가 `onTick` 을 오버라이드했는지 나타냅니다. 주 틱의 기본값이 이것입니다(`ReflectAccess<ComponentTickAccessTag>`). */
    template <typename T>
    struct HasOnTickOverride : std::bool_constant<ReflectAccess<ComponentTickAccessTag>::hasOnTickOverride<T>()>
    {
    };

    template <typename T>
    inline constexpr bool HasOnTickOverride_v = HasOnTickOverride<T>::value;

    /** @brief 타입 T(또는 그 조상 중 `Component` 가 아닌 것)가 `onSubTick` 을 오버라이드했는지 나타냅니다. 규칙은 `HasOnTickOverride` 와 같다. */
    template <typename T>
    struct HasOnSubTickOverride : std::bool_constant<ReflectAccess<ComponentTickAccessTag>::hasOnSubTickOverride<T>()>
    {
    };

    template <typename T>
    inline constexpr bool HasOnSubTickOverride_v = HasOnSubTickOverride<T>::value;
} // namespace sw
