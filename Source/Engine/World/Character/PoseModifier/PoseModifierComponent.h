/**
 * @file PoseModifierComponent.h
 * @brief 후처리 리그 컴포넌트입니다. 리그 에셋(`*.rig.xml`, IK, 제약, 스프링 본 노드 목록)을 그래프 뒤, 스키닝 앞(`AnimationPhase::PostProcess`)에서 실행합니다.
 * @details 평가는 자기 onTick 이 아니라 `AnimationSubsystem` 이 한다. 같은 오브젝트의 `SkeletalMeshComponent`(유닛)에 단계 작업으로 붙고, 유닛들은
 *          성분 단위로 병렬로 돈다. 대상이 다른 유닛의 본이나 소켓이면 그 유닛을 의존으로 등록해 모든 단계를 먼저 마치게 하고(최종 포즈를 읽는다), 고리가 생기면 로드 오류로 그 대상을 끈다.
 *          언리얼의 Control Rig(후처리 노드)와 IK Rig, 유니티의 Animation Rigging(Rig Builder, 제약 컴포넌트)에 해당한다.
 *          캐릭터 폴더에 둔다 — 소켓 세트(`SocketSet` · `ResolvedSocketTable`)와 물리 에셋을 읽어 애니메이션(아래 단)이 캐릭터를 보지 않게 한다(언리얼 Control Rig 도 플러그인으로 Engine 위에 있다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/IdentityToken.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Animation/Rig/RigInstance.h"
#include "Engine/Animation/Rig/RigNode.h"
#include "Engine/Animation/Scene/AnimationPhaseTaskLink.h"
#include "Engine/Animation/Scene/AnimationSubsystem.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Object/ComponentHandle.h"
#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct PhysicsAsset;

    class GameObject;
    class PoseModifierComponent;
    class ResolvedSocketTable;
    class RigAsset;
    class SceneComponent;
    class SkeletalAnimatorComponent;
    class SkeletalMeshComponent;
    class SocketSet;

    /**
     * @class PoseModifierCurveSource
     * @brief 리그(`RigInstance::setCurveSource`)가 노드 가중치 커브를 읽을 때 같은 유닛 애니메이터의 이번 프레임 커브 값을 줍니다. 컴포넌트가 하나 보관합니다.
     */
    class SW_API PoseModifierCurveSource final : public IRigCurveSource
    {
    public:
        explicit PoseModifierCurveSource( const PoseModifierComponent& owner );
        float32 getCurveValue( const hashed_string& curveName ) const override;

    private:
        const PoseModifierComponent& _owner;
    };

    /**
     * @class PoseModifierSocketResolver
     * @brief 리그(`RigInstance::initialize`)가 자기 유닛의 소켓 이름을 풀 때 해석된 소켓 테이블이나 소켓 에셋으로 답합니다. 컴포넌트가 하나 보관합니다.
     */
    class SW_API PoseModifierSocketResolver final : public IRigSocketResolver
    {
    public:
        explicit PoseModifierSocketResolver( const PoseModifierComponent& owner );
        RigSocketLookup findSocket( const hashed_string& socketName, hashed_string& outParentBone, BoneTransform& outLocal ) const override;

    private:
        const PoseModifierComponent& _owner;
    };

    /** @class PoseModifierComponent @brief 파일 머리말 참고. */
    REFLECT( Category = "Character", DisplayName = "Pose Modifier", Tooltip = "Post-process rig (IK, constraints, spring bones) evaluated after the animation graph and before skinning" )
    class SW_API PoseModifierComponent : public Component
    {
        friend class PoseModifierCurveSource;
        friend class PoseModifierSocketResolver;

    public:
        REFLECT_BODY();

        explicit PoseModifierComponent( GameObject& owner );
        ~PoseModifierComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        /** @brief 리그의 스프링 · 지글이 월드 자리로 든 입자를 옮깁니다. */
        void onWorldOriginShifted( const float3& delta ) override;
        void onPropertyChanged( PropertyName propertyName ) override;

        /** @brief 리그 에셋 경로를 바꾸고 다시 묶습니다. */
        void          setRigPath( string_view path );
        const string& getRigPath() const { return _rigPath.path(); }
        /** @brief 리그를 런타임에 정합니다(저장되지 않으며, 절차 생성에 씁니다). */
        void setRigAsset( shared_ptr<const RigAsset> asset );
        /** @brief 자기 유닛의 소켓 에셋 경로입니다(`*.sockets.xml`, 소켓 대상이 쓴다). */
        void setSocketSetPath( string_view path );
        /** @brief 자기 유닛의 소켓을 런타임에 정합니다. */
        void setOwnSockets( shared_ptr<const SocketSet> sockets );
        /** @brief 스프링 공유 충돌체를 읽을 물리 에셋 경로입니다(뼈의 구와 캡슐). */
        void setPhysicsAssetPath( string_view path );

        /**
         * @brief 리그의 `skeletalMesh` 이름에 유닛을 연결합니다(장비 부품, 다른 캐릭터). @p sockets 는 그 유닛의 소켓 에셋입니다(소켓 대상이 씁니다).
         * @details 연결하지 않은 이름은 자식에서 먼저, 그다음 매니저 전체에서 같은 이름의 오브젝트를 찾는다. 외형 통합은 이 함수로 슬롯 유닛을 연결한다.
         */
        void linkUnit( const hashed_string& skeletalMeshName, SkeletalMeshComponent* pSkeletalMesh, shared_ptr<const SocketSet> sockets = nullptr );
        /**
         * @brief 리그의 `skeletalMesh` 이름에 본 없는 강체 오브젝트(정적 메시 무기 같은 장비 부품)를 연결합니다. 그 유닛의 소켓 대상은 "오브젝트 월드 × 소켓 로컬" 로 풀립니다.
         * @details 소켓 로컬은 오브젝트 원점 기준이다(강체 부품의 루트, 외형 소켓 테이블의 강체 유닛과 같은 규약). 본 대상은 오류다. 의존은 걸지 않는다. 부품 위치는
         *          지난 프레임 값이므로 손에 붙은 부품은 `space` 로 손 본 기준으로 받아야 늦지 않는다. @p pObject 가 nullptr 이면 연결을 풀고 그 대상은 값이 없다(노드가 쉰다).
         */
        void linkRigidUnit( const hashed_string& skeletalMeshName, GameObject* pObject, shared_ptr<const SocketSet> sockets );
        /**
         * @brief `linkRigidUnit` 과 같되 소켓 로컬의 기준이 오브젝트 루트가 아니라 컴포넌트 @p pFrame 입니다(카메라 자식인 1인칭 총처럼 오브젝트를 따로 두지 않는 부품).
         * @details 위치는 지난 프레임 값일 수 있다 — 같은 틱 그룹의 카메라가 먼저 돌면 이번 프레임 값이다. @p pFrame 이 nullptr 이면 연결을 풀고 노드가 쉰다.
         */
        void linkRigidComponentUnit( const hashed_string& skeletalMeshName, SceneComponent* pFrame, shared_ptr<const SocketSet> sockets );
        /** @brief 리그의 `object` 이름에 오브젝트를 겁니다. 걸지 않은 이름은 같은 이름의 오브젝트를 찾습니다. */
        void linkObject( const hashed_string& objectName, GameObject* pObject );
        /** @brief 리그의 점 대상(`point`) @p targetName 에 월드 점을 넣습니다. @p bActive 가 false 면 대상의 `blend_speed` 로 놓습니다. 그 대상이 없는 리그면 아무것도 하지 않습니다. */
        void setTargetPoint( const hashed_string& targetName, const float3& worldPoint, bool bActive );
        /** @brief 점 대상의 지금 섞임 비율(0..1)입니다. 없으면 0 입니다. */
        float32 getTargetPointWeight( const hashed_string& targetName ) const;
        /**
         * @brief 해석된 외형의 소켓 테이블을 연결합니다(참조만 합니다). 소켓 대상의 이름(`MainHand.Grip`)을 이 테이블에서 먼저 찾고, 그 소켓의 유닛을 @p listUnitByIndex
         *        (테이블의 유닛 번호에서 유닛으로 가는 목록)에서 고릅니다. 표면 기준 소켓의 체형 보정은 따르지 않습니다(부모 본 + 소켓 로컬).
         */
        void setSocketTable( const ResolvedSocketTable* pTable, const vector<SkeletalMeshComponent*>& listUnitByIndex );

        /** @brief 시퀀서 슬롯 가중치를 정합니다(그 슬롯을 쓰는 노드에 곱합니다). */
        void setSlotWeight( const hashed_string& slotName, float32 weight ) { _instance.setSlotWeight( slotName, weight ); }
        /** @brief 시퀀서 슬롯을 해제합니다. */
        void clearSlotWeight( const hashed_string& slotName ) { _instance.clearSlotWeight( slotName ); }
        /** @brief 시퀀서 슬롯 가중치입니다. 정하지 않은 슬롯은 1 입니다(시퀀서가 키를 찍을 때 지금 값으로 읽는다). */
        float32 getSlotWeight( const hashed_string& slotName ) const { return _instance.getSlotWeight( slotName ); }
        /** @brief 노드 조절 값(부모 바꾸기의 `parent` 등)을 정합니다. 노드나 조절이 없으면 false 를 반환합니다. */
        FUNCTION( Category = "Rig", Exec )
        bool setNodeControl( const hashed_string& nodeName, const hashed_string& control, float32 value ) { return _instance.setNodeControl( nodeName, control, value ); }
        /** @brief 리그 노드의 출력 값을 읽습니다(지난 평가 — `RigNode::getOutputValue`). 리그가 묶이지 않았거나 노드 · 출력이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetNodeOutputValue( const hashed_string& nodeName, const hashed_string& output, float32& outValue ) const
        {
            return _instance.tryGetNodeOutputValue( nodeName, output, outValue );
        }
        /** @brief 땅 질의를 바꿉니다(빌림, nullptr 이면 씬 물리). */
        void setGroundQuery( const IRigGroundQuery* pQuery ) { _pGroundQueryOverride = pQuery; }
        /** @brief 켜고 끕니다. 끄면 쉬는 유닛처럼 비용이 없습니다. */
        void setRigEnabled( bool bEnabled );
        bool isRigEnabled() const { return _bRigEnabled == SW_TRUE; }
        /** @brief 스프링과 부모 바꾸기 상태를 버립니다(순간이동 뒤에 호출합니다). */
        void resetRig() { _instance.reset(); }

        /** @brief 리그가 묶여 돌 준비가 됐는지입니다. */
        bool isRigReady() const { return _instance.isInitialized(); }
        /** @brief 포즈 구동이 낸 보정 모프 가중치입니다(모든 단계 뒤 게임 스레드에서 읽습니다). GPU 모프 풀은 아직 이름 모프를 받지 않습니다. */
        const vector<RigNamedWeight>& getMorphWeights() const { return _instance.getMorphWeights(); }
        /** @brief 실행 상태를 반환합니다(테스트와 진단용). */
        RigInstance&       getRigInstance() { return _instance; }
        const RigInstance& getRigInstance() const { return _instance; }
        /**
         * @brief 지난 프레임 준비(`prepareFrame`)가 리그에 넘긴 유닛 월드입니다(진단).
         * @details 월드에 고정한 대상(다른 오브젝트의 소켓 · 오브젝트 · 땅)은 이 월드로 모델 공간에 옮겨 푼다 — 그 뒤 같은 프레임에 유닛을 옮기면 그려진 손 · 발이 대상에서 옮긴 만큼 어긋난다.
         */
        const float4x4& getPreparedWorldMatrix() const { return _worldFromModel; }

    private:
        /** @brief 바깥 대상 하나의 런타임 상태입니다. */
        struct ExternalTarget
        {
            float4x4                                _skeletalMeshToModel{}; ///< 대상 유닛 모델에서 내 유닛 모델로 가는 변환이다(프레임 시작에 기록한다).
            BoneTransform                           _socketLocal{};         ///< 대상 본 기준 오프셋이다(소켓 로컬 × 데이터 오프셋).
            const SkeletalMeshComponent*            _pFrameUnit{ nullptr }; ///< 이번 프레임에 찾은 대상 유닛이다(프레임 시작부터 평가가 끝날 때까지만 참조한다).
            TComponentHandle<SkeletalMeshComponent> _skeletalMesh{};        ///< 다른 유닛(본이나 소켓 대상)이다.
            GameObjectHandle                        _object{};              ///< 오브젝트를 대상으로 삼는다.
            TComponentHandle<SceneComponent>        _frame{};               ///< 컴포넌트를 대상으로 삼는다(`linkRigidComponentUnit`).
            optional<uint32>                        _skeletalMeshBone{};    ///< 대상 유닛의 본이다(없으면 유닛 원점).
            optional<uint32>                        _spaceBone{};           ///< `space` 에 지정한 내 유닛의 본이다.
            float3                                  _point{};               ///< 점 대상의 월드 점이다(`setTargetPoint`).
            float32                                 _pointWeight{ 0.0f };
            uint8                                   _bHostPoint{ SW_FALSE };
            uint8                                   _bPointActive{ SW_FALSE };
            uint8                                   _bBound{ SW_FALSE };
            uint8                                   _bLive{ SW_FALSE }; ///< 평가 중(워커)에 대상 유닛의 이번 프레임 포즈를 읽는다(의존을 건 대상)

            /** @brief 대상 유닛 @p unit 의 지금 포즈로 본 대상 변환(내 유닛 모델 공간)입니다. 본이 없거나 범위 밖이면 유닛 원점 기준이다. */
            float4x4 computeUnitTargetInModel( const SkeletalMeshComponent& unit ) const;
        };

        struct SkeletalMeshBinding
        {
            hashed_string                           _name{};
            SharedAssetRef<SocketSet>               _sockets{};
            TComponentHandle<SkeletalMeshComponent> _skeletalMesh{};
            GameObjectHandle                        _rigidObject{}; ///< 강체 유닛(`linkRigidUnit`)이면 그 오브젝트다. 이때 `_skeletalMesh` 은 비어 있다
            TComponentHandle<SceneComponent>        _rigidFrame{};  ///< 컴포넌트가 기준인 강체 유닛(`linkRigidComponentUnit`)이면 그 컴포넌트다
        };

        struct ObjectBinding
        {
            hashed_string    _name{};
            GameObjectHandle _object{};
        };

        /** @brief 유닛, 에셋, 대상을 다시 바인딩합니다(게임 스레드). */
        void linkRig();
        /** @brief 소켓 · 본 대상이 가리키는 유닛과 본(소켓이면 부모 본과 소켓 로컬)입니다. */
        struct SocketTargetResolution
        {
            SkeletalMeshComponent* _pTargetUnit{ nullptr };
            GameObject*            _pRigidObject{ nullptr }; ///< 강체 유닛의 소켓이면 그 오브젝트다(`_socketLocal` 이 오브젝트 원점 기준)
            SceneComponent*        _pRigidFrame{ nullptr };  ///< 컴포넌트가 기준인 강체 유닛의 소켓이면 그 컴포넌트다(`_socketLocal` 이 컴포넌트 원점 기준)
            hashed_string          _boneName{};
            BoneTransform          _socketLocal{};
            bool                   _bSocketRoot{ false };
        };
        /** @brief 바깥 대상을 오브젝트와 유닛에 연결하고 의존을 등록합니다. */
        void resolveExternalTargets();
        /** @brief 같은 이름의 유닛 연결이 있으면 @p binding 으로 바꾸고 없으면 더한 뒤, 대상을 다시 묶습니다(`linkUnit` · `linkRigidUnit` · `linkRigidComponentUnit` 공통). */
        void setUnitBinding( const SkeletalMeshBinding& binding );
        /** @brief 유닛 · 소켓 대상이 가리키는 유닛과 본을 찾습니다. 소켓이 없으면 오류를 남기고 false 이며, 아직 유닛이 없는 것은 true 로 두고 `_pTargetUnit` 이 null 입니다. */
        [[nodiscard]] bool resolveSocketTarget( const RigTargetDef& def, string_view label, SocketTargetResolution& outResolved ) const;
        /** @brief 묶을 때 건 의존을 뗍니다. */
        void releaseDependencies();
        /** @brief 이름의 유닛(명시 → 자식 → 매니저)입니다. */
        SkeletalMeshComponent* findUnitByName( const hashed_string& skeletalMeshName, shared_ptr<const SocketSet>* pOutSockets ) const;
        /** @brief 리그에 자기 유닛의 소켓을 이름으로 찾는 대상이 있으면 true 입니다(소켓 출처가 올 때까지 묶기를 미룬다 — `linkRig`). */
        bool needsSockets() const;
        /** @brief 이름의 명시 연결입니다. 없으면 nullptr 입니다. */
        const SkeletalMeshBinding* findUnitBinding( const hashed_string& skeletalMeshName ) const;
        /** @brief 이름의 오브젝트(명시 → 매니저)입니다. */
        GameObject* findObjectByName( const hashed_string& objectName ) const;
        /** @brief @p pUpstream 을 의존으로 걸면 고리가 생기는지입니다. */
        bool hasCycleWith( const SkeletalMeshComponent* pUpstream ) const;
        /** @brief 물리 에셋의 구와 캡슐을 스프링 공유 충돌체로 옮깁니다. */
        void loadSharedColliders();
        // 유닛 단계 작업의 훅(`AnimationPhaseTaskTable`, `linkRig` 이 표를 짓는다). 커브 출처와 소켓 해석은 `PoseModifierCurveSource` · `PoseModifierSocketResolver` 가 따로 맡는다.
        bool isAnimationActive() const;
        /** @brief 켜져 있고 평가할 노드(켜짐 · 가중치 > 0 · LOD 로 꺼지지 않음)가 있을 때만 포즈를 쓴다 — `RigInstance::canWritePose`, 평가가 같은 판정으로 건너뛴다. */
        AnimationPoseAccess getPoseAccess() const;
        void                runAnimationPhase( AnimationPhase phase, SkeletalMeshComponent& skeletalMesh, const AnimationFrameContext& context );
        void                onAnimationMeshDetached( SkeletalMeshComponent& skeletalMesh );
        /** @brief 게임 스레드 준비입니다(단계 작업의 준비 훅). */
        void prepareFrame( SkeletalMeshComponent& skeletalMesh, const AnimationFrameContext& context );
        /** @brief 워커 평가입니다(PostProcess). */
        void evaluateFrame( SkeletalMeshComponent& skeletalMesh );

    private:
        PROPERTY( Category = "Rig", DisplayName = "Rig", Tooltip = "Post-process rig asset (*.rig.xml): ordered IK / constraint / spring nodes" )
        AssetRef<RigAsset> _rigPath;
        PROPERTY( Category = "Rig", DisplayName = "Sockets", Tooltip = "This skeletalMesh's socket asset (*.sockets.xml) for socket targets" )
        AssetRef<SocketSet> _socketSetPath;
        PROPERTY( Category = "Rig", DisplayName = "Physics Asset", Tooltip = "Sphere / capsule bodies used as spring bone colliders" )
        AssetRef<PhysicsAsset> _physicsAssetPath;

        PROPERTY( Transient )
        PoseModifierCurveSource _curveSource; ///< 리그의 커브 출처다(`_instance` 가 빌린다)
        PROPERTY( Transient )
        PoseModifierSocketResolver _socketResolver;  ///< 리그의 자기 유닛 소켓 해석이다(`_instance` 가 빌린다)
        Subscription               _boneRequirement; ///< 리그가 묶은 본을 유닛 본 LOD 의 핵심 본으로 지키는 구독(`SkeletalMeshComponent::requireBones`)
        PROPERTY( Transient )
        RigInstance               _instance;
        SharedAssetRef<RigAsset>  _asset;
        SharedAssetRef<SocketSet> _ownSockets;
        PROPERTY( Transient )
        vector<ExternalTarget> _listExternal;
        PROPERTY( Transient )
        vector<SkeletalMeshBinding> _listUnitBinding;
        PROPERTY( Transient )
        vector<ObjectBinding> _listObjectBinding;
        PROPERTY( Transient )
        vector<TComponentHandle<SkeletalMeshComponent>> _listDependency; ///< 이 컴포넌트가 등록한 의존이다(해제할 때 쓴다).
        PROPERTY( Transient )
        vector<TComponentHandle<SkeletalMeshComponent>> _listTableUnit; ///< 소켓 테이블의 유닛 번호에서 유닛으로 가는 목록이다.
        PROPERTY( Transient )
        unique_ptr<IRigGroundQuery> _groundQuery; ///< 씬 물리를 감싼 땅 질의다.
        PROPERTY( Transient )
        float4x4                         _worldFromModel;
        const ResolvedSocketTable*       _pSocketTable;
        const IRigGroundQuery*           _pGroundQueryOverride;
        const SkeletalAnimatorComponent* _pFrameAnimator;  ///< 이번 프레임의 같은 유닛 애니메이터(커브 출처, 프레임 시작에 찾음)
        AnimationPhaseTaskLink           _phaseTaskLink;   ///< 같은 오브젝트의 유닛에 건 단계 작업
        IdentityToken                    _boundSkeletonID; ///< 마지막으로 묶으려 한 유닛 스켈레톤의 내용 토큰(바뀌면 프레임 준비가 다시 묶는다, 유닛이 없으면 빈 토큰)
        IdentityToken                    _boundContentID;  ///< 마지막으로 묶은 리그의 내용 토큰(들고 있어 지운 리그의 주소가 새 리그와 같아 보이지 않는다)
        PROPERTY( Category = "Rig", DisplayName = "Enabled", Tooltip = "Evaluate the rig; disabled rigs cost nothing" )
        uint8                  _bRigEnabled : 1;
        [[maybe_unused]] uint8 _reserved    : 7;
    };
} // namespace sw
