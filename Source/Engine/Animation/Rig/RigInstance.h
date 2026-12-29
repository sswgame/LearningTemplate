/**
 * @file RigInstance.h
 * @brief 리그 에셋 하나를 유닛 하나에 묶은 실행 상태입니다. 복제한 노드, 대상 값, 가중치(커브, 시퀀서 슬롯), 모프 출력을 담습니다.
 * @details 오브젝트를 모르는 순수 실행기다. 호스트(`PoseModifierComponent`)가 게임 스레드에서 `prepare` 를, 워커에서 `evaluate` 를 호출하고,
 *          바깥 대상(다른 유닛이나 오브젝트)의 값을 프레임마다 넣는다. 그래서 오브젝트 없이 테스트할 수 있다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Animation/Rig/RigCharacterInput.h"
#include "Engine/Animation/Rig/RigIKSolver.h"
#include "Engine/Animation/Rig/RigNamedWeight.h"
#include "Engine/Animation/Rig/RigNode.h"
#include "Engine/Animation/Rig/RigPoseBuffer.h"
#include "Engine/Animation/Rig/RigSpringChain.h"
#include "Engine/Animation/Scene/AnimationLODState.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class RigAsset;

    /** @brief 소켓 이름을 푼 결과입니다. */
    ENUM()
    enum class RigSocketLookup : uint8
    {
        Missing = 0, ///< 소켓이 없다.
        OwnUnit,     ///< 이 유닛의 소켓이다. 부모 본과 로컬로 작업 포즈에서 바로 읽는다.
        OtherUnit,   ///< 해석된 외형에 있는 다른 유닛의 소켓(`MainHand.Grip`)이다. 호스트가 바깥 대상 값으로 넣는다.
    };

    /** @brief 유닛의 소켓 이름을 (부모 본, 로컬 변환)으로 풀어 주는 인터페이스입니다. 소켓 에셋이나 해석된 소켓 테이블을 가진 쪽이 구현합니다. */
    class IRigSocketResolver
    {
    public:
        IRigSocketResolver()                                       = default;
        virtual ~IRigSocketResolver()                              = default;
        IRigSocketResolver( const IRigSocketResolver& )            = delete;
        IRigSocketResolver& operator=( const IRigSocketResolver& ) = delete;

        /** @brief 소켓의 부모 본과 부모 기준 로컬 변환입니다(자기 유닛일 때). 다른 유닛 소켓이면 `OtherUnit` 만 알립니다. */
        virtual RigSocketLookup findSocket( const hashed_string& socketName, hashed_string& outParentBone, BoneTransform& outLocal ) const = 0;
    };

    /** @class RigInstance @brief 파일 머리말 참고. */
    REFLECT( DevReflect )
    class SW_API RigInstance
    {
    public:
        /** @brief 호스트가 프레임마다 넣는 바깥 대상 값입니다(유닛 모델 공간). */
        struct TargetValue
        {
            RigidTransform   _pose{};
            optional<uint32> _relativeBone{}; ///< 있으면 `_pose` 가 이 본 기준의 상대 변환이며, 평가할 때 현재 그 본에 적용한다.
            float32          _weight{ 1.0f }; ///< IK 노드가 애니메이션 끝 본에서 대상으로 섞는 비율이다(`Point` 대상이 켜고 끌 때)
            uint8            _bValid{ SW_FALSE };
        };

        REFLECT_BODY( DevReflect );
        RigInstance();
        ~RigInstance();
        RigInstance( const RigInstance& )            = delete;
        RigInstance& operator=( const RigInstance& ) = delete;

        /**
         * @brief 에셋의 노드를 복제해 스켈레톤에 바인딩합니다. 모르는 본, 대상, 소켓은 오류이며 false 를 반환합니다(인스턴스는 빈 채로 남습니다).
         * @param pOwnSockets 자기 유닛의 소켓을 찾아 주는 인터페이스입니다(소켓 대상이 없으면 nullptr 이어도 됩니다).
         */
        [[nodiscard]] bool initialize( const shared_ptr<const RigAsset>& asset, const Skeleton& skeleton, const IRigSocketResolver* pOwnSockets, string_view label );
        /** @brief 비웁니다. */
        void                            shutdown();
        bool                            isInitialized() const { return _asset != nullptr; }
        const SharedAssetRef<RigAsset>& getAsset() const { return _asset; }

        // --- 대상 ---
        uint32              getTargetCount() const { return static_cast<uint32>( _listTargetDef.size() ); }
        const RigTargetDef& getTargetDef( uint32 targetIndex ) const { return _listTargetDef[targetIndex]; }
        /** @brief 이름의 대상 번호입니다. 없으면 없음입니다. */
        optional<uint32> findTargetIndex( const hashed_string& name ) const;
        /** @brief 호스트가 값을 넣어야 하는 대상인지 반환합니다(다른 유닛, 오브젝트, 다른 유닛의 해석된 소켓). */
        bool isTargetExternal( uint32 targetIndex ) const { return _listTargetAnchor[targetIndex]._type == TargetAnchorType::External; }
        /** @brief 바깥 대상의 이번 프레임 값을 넣습니다(평가 전). */
        void setExternalTarget( uint32 targetIndex, const TargetValue& value );
        /**
         * @brief 자기 유닛 대상(본 · 소켓)이 붙은 본과 그 본 기준의 합친 오프셋(데이터 오프셋 × 소켓 로컬)입니다. 에디터의 대상 오프셋 기즈모가 부모 공간을 되짚는 데 씁니다.
         * @param outBone 대상의 본 번호입니다. 부모가 빈 소켓(유닛 루트 기준)이면 비어 있습니다.
         * @return 바깥 대상(다른 유닛 · 오브젝트)이거나 번호가 범위 밖이면 false 입니다.
         */
        [[nodiscard]] bool tryGetOwnTargetBinding( uint32 targetIndex, optional<uint32>& outBone, BoneTransform& outCombinedOffset ) const;
        /**
         * @brief 대상의 지금 모델 공간 변환입니다(워커). 값이 없으면 false 입니다.
         * @details 접촉 대상(`RigTargetType::Trace`)은 닿은 면 + 법선 × `surface_offset` 이고, 회전은 모델 +Y 를 면 법선으로 돌린 것 × 데이터 회전이다. 가중치가 0 이면 false 다.
         */
        [[nodiscard]] bool tryResolveTarget( uint32 targetIndex, RigPoseBuffer& pose, RigidTransform& outTarget ) const;
        /** @brief 대상의 이번 프레임 가중치입니다(0..1). 접촉 대상은 닿고 놓을 때 `blend_speed` 로 오르내리고, 그 밖의 대상은 늘 1 입니다. */
        float32 getTargetWeight( uint32 targetIndex ) const;

        // --- 가중치 ---
        /** @brief 노드 가중치를 움직일 커브 출처입니다(빌림). */
        void setCurveSource( const IRigCurveSource* pSource ) { _pCurveSource = pSource; }
        /** @brief 시퀀서 슬롯 가중치를 정합니다(그 슬롯을 쓰는 노드에 곱해집니다). */
        void setSlotWeight( const hashed_string& slotName, float32 weight );
        /** @brief 시퀀서 슬롯 가중치입니다. 정하지 않았거나 해제한 슬롯은 1 입니다(곱해도 노드 가중치가 그대로인 값 — `clearSlotWeight` 와 같은 뜻). */
        float32 getSlotWeight( const hashed_string& slotName ) const;
        /** @brief 노드의 이번 프레임 가중치입니다(0..1, 켜짐 · 기본 가중치 · 커브 · 슬롯 · LOD 가중치의 곱). */
        float32 computeNodeWeight( uint32 nodeIndex ) const;
        /**
         * @brief 이번 프레임 평가가 포즈를 바꿀 수 있는 노드가 하나라도 있는지 반환합니다(마지막 `prepare` 기준, 게임 스레드에서 정해진 값만 본다).
         * @details 화면 크기 LOD 로 꺼졌거나 꺼진 노드, 가중치(곱하기 슬롯 가중치)가 0 인 노드는 평가가 건너뛴다. 커브로 가중치를 움직이는 노드는 커브 값이 기본 포즈 단계에서야
         *          정해지므로 0 으로 확정할 수 없어 "바꿀 수 있다" 로 센다. 거짓이면 `evaluate` 는 포즈를 건드리지 않는다 — 호스트는 이 값으로 포즈 접근(`AnimationPoseAccess`)을 선언한다.
         */
        bool canWritePose() const;

        // --- 노드 ---
        uint32         getNodeCount() const { return static_cast<uint32>( _listNode.size() ); }
        RigNode&       getNode( uint32 nodeIndex ) { return *_listNode[nodeIndex]; }
        const RigNode& getNode( uint32 nodeIndex ) const { return *_listNode[nodeIndex]; }
        /** @brief 이름의 노드입니다. 없으면 nullptr 입니다. */
        RigNode* findNode( const hashed_string& name ) const;
        /** @brief 노드의 조절 값을 정합니다(부모 바꾸기의 활성 부모 등). 노드나 조절이 없으면 false 를 반환합니다. */
        bool setNodeControl( const hashed_string& nodeName, const hashed_string& control, float32 value ) const;
        /** @brief 노드의 출력 값을 읽습니다(`RigNode::getOutputValue`). 노드나 출력이 없으면 false 입니다. */
        [[nodiscard]] bool tryGetNodeOutputValue( const hashed_string& nodeName, const hashed_string& output, float32& outValue ) const;

        // --- 출력 ---
        /** @brief 포즈 구동이 낸 모프 가중치입니다(평가마다 다시 씁니다). */
        const vector<RigNamedWeight>& getMorphWeights() const { return _listMorphWeight; }
        /** @brief 모프 가중치를 더합니다(노드가 평가 중에 부릅니다). */
        void addMorphWeight( const hashed_string& name, float32 weight );
        /** @brief 공유 스프링 충돌체입니다(물리 에셋이나 호스트 데이터). `use_shared_colliders` 인 스프링 노드가 씁니다. */
        void                             setSharedColliders( const vector<RigSpringCollider>& listCollider ) { _listSharedCollider = listCollider; }
        const vector<RigSpringCollider>& getSharedColliders() const { return _listSharedCollider; }
        /** @brief 풀이 공간(2D 면 평면)입니다. */
        const RigSolveSpace& getSolveSpace() const { return _space; }
        /**
         * @brief 몸 입력(발 들림 · 지글 물성 · 동작 배율 · 충격)입니다. 외형이 게임 스레드에서 넣고 노드가 읽는다.
         * @details 발 디딤 IK 는 `getBodyInput().getFootLift()` 만큼 발바닥을 땅 위에 둔다 — 굽 높이를 두 번째 IK 없이 기존 IK 의 입력으로 받는다.
         */
        RigCharacterInput&       getBodyInput() { return _bodyInput; }
        const RigCharacterInput& getBodyInput() const { return _bodyInput; }

        // --- 실행 ---
        /**
         * @brief 게임 스레드 준비 단계입니다. 프레임마다 호출하며, LOD 로 평가를 건너뛰는 프레임에도 호출합니다. 지난 평가 뒤의 시간을 모읍니다.
         * @details LOD 등급이 노드의 `max_lod` 보다 높으면 그 노드의 LOD 가중치를 페이드로 내리고, 0 에 닿는 순간 상태를 버린다(`RigNode::reset`).
         *          다시 켜지면 0 부터 오르므로 스프링 · IK 가 애니메이션 포즈에서 튀지 않고 섞여 들어온다.
         */
        void prepare( const RigPrepareContext& context );
        /** @brief 노드의 LOD 가중치(마지막 `prepare` 기준, 0 이면 LOD 로 꺼짐)입니다. `computeNodeWeight` 가 이미 곱한다. */
        float32 getNodeLODWeight( uint32 nodeIndex ) const { return _listNodeLODFade[nodeIndex]._weight; }
        /** @brief 노드를 순서대로 평가해 @p inoutLocalPose 를 고칩니다(워커). */
        void evaluate( Pose& inoutLocalPose, const vector<int32>& listParent, const float4x4& worldFromModel );
        /** @brief 노드 상태를 모두 버립니다(순간이동이나 다시 켤 때). */
        void reset();
        /** @brief 노드가 월드 자리로 든 시뮬레이션 상태를 옮깁니다(월드 원점 이동). */
        void applyWorldOffset( const float3& delta );
        /** @brief 묶은 자기 유닛 본(대상 본과 노드가 쓰는 본)을 @p inoutListBone 에 덧붙입니다. 본 LOD 가 이 본을 핵심 본으로 지킵니다. */
        void collectBoundBones( vector<uint32>& inoutListBone ) const;

    private:
        /** @brief 대상이 무엇에 붙는지입니다. 본 번호는 `Bone` 일 때만 뜻이 있다(예전에는 한 int 칸에 -1 · -2 를 섞었다). */
        ENUM()
        enum class TargetAnchorType : uint8
        {
            External = 0, ///< 호스트가 값을 넣는 대상(다른 유닛, 오브젝트, 다른 유닛의 해석된 소켓)
            ModelOrigin,  ///< 유닛 루트(모델 원점) 기준 소켓
            Bone,         ///< 자기 유닛의 본
        };

        /** @brief 자기 유닛 대상의 붙는 곳입니다. */
        struct TargetAnchor
        {
            TargetAnchorType _type{ TargetAnchorType::External };
            uint32           _bone{ 0 }; ///< `_type` 가 `Bone` 일 때만 쓴다
        };

        /** @brief 접촉 대상 하나의 상태입니다. 원점은 워커(평가)가, 닿은 점 · 가중치는 게임 스레드(준비)가 쓴다 — 프레임 순서로 갈린다. */
        struct ContactState
        {
            float3  _originModel{};                   ///< 지난 평가의 애니메이션 포즈에서 광선 본의 모델 위치
            float3  _hitModel{};                      ///< 마지막으로 닿은 점(모델) — 놓은 뒤에도 가중치가 0 이 될 때까지 쓴다
            float3  _normalModel{ 0.0f, 1.0f, 0.0f }; ///< 마지막으로 닿은 면의 법선(모델)
            float32 _weight{ 0.0f };
        };

        /** @brief 접촉 대상마다 광선을 쏘고 가중치를 옮깁니다(준비 단계). */
        void traceContacts( const RigPrepareContext& context );

        /** @brief `computeNodeWeight` 의 본체입니다 — 커브 가중치가 있는 노드에는 @p curveFactor 를 곱한다. 커브 값을 아직 모르는 `canWritePose` 도 같은 곱셈을 쓴다. */
        float32 computeNodeWeightWithCurve( uint32 nodeIndex, float32 curveFactor ) const;

    private:
        SharedAssetRef<RigAsset>    _asset;
        vector<RigTargetDef>        _listTargetDef;
        vector<TargetValue>         _listTargetValue;
        vector<TargetAnchor>        _listTargetAnchor; ///< 대상마다 붙는 곳(바깥 · 모델 원점 · 자기 유닛 본)이다.
        vector<BoneTransform>       _listTargetOffset; ///< 자기 유닛 대상의 본 기준 오프셋이다(소켓 로컬이나 데이터 오프셋).
        vector<ContactState>        _listContact;      ///< 대상마다 접촉 상태다(`RigTargetType::Trace` 인 칸만 쓴다).
        vector<unique_ptr<RigNode>> _listNode;
        vector<vector<uint32>>      _listNodeWrittenBone;
        vector<AnimationLODFade>    _listNodeLODFade; ///< 노드마다 LOD 가중치다(`_listNode` 와 인덱스가 같다).
        vector<RigNamedWeight>      _listSlotWeight;  ///< 시퀀서가 정한 슬롯 가중치(없는 슬롯은 1 — `getSlotWeight`)
        vector<RigNamedWeight>      _listMorphWeight;
        vector<RigSpringCollider>   _listSharedCollider;
        vector<BoneTransform>       _listBlendScratch;
        RigPoseBuffer               _pose;
        RigCharacterInput           _bodyInput; ///< 외형이 넣는 몸 입력(`getBodyInput`)
        RigSolveSpace               _space;
        const IRigCurveSource*      _pCurveSource;
        float3                      _worldGravity; ///< 마지막 준비 단계가 받은 월드 중력이다.
        float32                     _pendingDeltaSeconds;
        PROPERTY( NoSave )
        DevCounter _evaluationCount;
    };
} // namespace sw
