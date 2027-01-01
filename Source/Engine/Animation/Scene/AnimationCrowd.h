/**
 * @file AnimationCrowd.h
 * @brief 군중 포즈 공유입니다. 같은 상태의 캐릭터들이 평가한 포즈 하나와 스키닝 결과 구간 하나를 나눕니다(언리얼의 Animation Sharing 에 해당).
 * @details 묶음(`AnimationCrowdBucket`)의 키는 (스켈레톤, 스킨 원본 메시, 클립, 재생 속도, 루트 고정, 변형 번호)입니다. 변형 번호는 클립 한 바퀴를
 *          `variations_per_clip` 개의 위상으로 나눈 것이고, 묶음의 시간은 군중 시계에 그 위상을 더한 값이라 어긋나지 않습니다(캐릭터의 시간과 반 구간 안쪽).
 *          묶음은 스킨 원본 메시와 스킨 칸(`AnimationSkinAllocation`) 하나를 가지고, 멤버는 그 칸을 그려 한 결과 구간, 한 팔레트가 됩니다(배치는 같은 메시의 모든 캐릭터와 하나다).
 *          반복 클립 둘 사이를 섞는 중인 유닛은 섞기 묶음(언리얼 Animation Sharing 의 블렌드 액터)을 나눈다 — 같은 출발 묶음에서 같은 프레임에 같은 전이를
 *          시작한 유닛들이 한 묶음이다(`joinBlendBucket`). 레이어, 시퀀서 덮어쓰기, 반복하지 않는 클립처럼 나눌 수 없는 프레임의 유닛은 원본을 자기 칸으로
 *          혼자 평가합니다. LOD 가 아주 멀다고 판단한 유닛은 정점 애니메이션(VAT) 메시로 넘어가 CPU 포즈도 GPU 스키닝도 없습니다(`getOrCreateVertexAnimationMesh`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Identity/IdentityToken.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Task/TaskHandle.h"
#include "Core/Time/Duration.h"

#include "Engine/Animation/Scene/AnimationSkinAllocation.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Base/EngineFwd.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct MeshVertexAnimation;

    class AnimationClip;
    class AnimationCrowdBucket;
    class EngineDefaultAssetsSubsystem;
    class Mesh;
    class Skeleton;

    /**
     * @enum AnimationCrowdMode
     * @brief 유닛이 군중 공유에서 어느 상태인지 나타냅니다.
     */
    ENUM()
    enum class AnimationCrowdMode : uint8
    {
        Own = 0,         ///< 공유를 켜지 않았다. 자기 사본 메시와 자기 포즈를 쓴다
        Shared,          ///< 묶음의 포즈와 메시를 나눈다(포즈 단계를 처리하지 않는다)
        Solo,            ///< 공유를 켰지만 이번 상태는 나눌 수 없다. 자기 스킨 칸으로 혼자 평가한다
        VertexAnimation, ///< 아주 멀다. VAT 메시를 그린다(CPU 포즈와 GPU 스키닝이 없다)
    };

    /**
     * @enum SkinningMethod
     * @brief 본 가중치로 정점을 섞는 방식입니다(GPU 스키닝 컴퓨트 mesh_skin.hlsl 이 유닛 · 군중 묶음마다 고른다).
     * @details 선형(LBS)은 행렬을 가중 합하고, 듀얼 쿼터니언(DQS)은 회전 · 이동을 듀얼 쿼터니언으로 섞어(스케일은 따로 선형) 비틀린 관절이 가늘어지지 않는다(캔디 래퍼).
     *          Maya · Blender 의 Skin/Armature "Dual Quaternion" 과 같은 선택이다(언리얼 · 유니티는 기본이 선형). 비용은 DQS 가 조금 더 크다.
     *          군중 묶음의 열쇠에 들어 같은 방식의 유닛끼리만 팔레트를 나눈다 — 그래서 유닛 컴포넌트가 아니라 군중과 같은 층에 둔다.
     */
    ENUM()
    enum class SkinningMethod : uint8
    {
        Linear = 0,     ///< 행렬 가중 합(기본). 스케일 · 전단도 그대로 섞인다.
        DualQuaternion, ///< 듀얼 쿼터니언 혼합 — 비틀림에서 부피를 지킨다. 스케일은 축별 선형 혼합이다.
    };

    /**
     * @struct AnimationSharedPoseRequest
     * @brief 유닛이 "이번 프레임 포즈를 나눌 수 있다"고 답할 때의 내용입니다(`AnimationPhaseTaskTable::_describeSharedPose`).
     */
    struct AnimationSharedPoseRequest
    {
        const AnimationClip* _pClip{ nullptr };                         ///< 지금 재생하는 반복 클립 하나
        float32              _time{ 0.0f };                             ///< 유닛 자신의 클립 시간(초)이다. 변형 구간을 고르는 데 쓴다
        float32              _playRate{ 1.0f };                         ///< 재생 속도 배율(키의 일부)
        const AnimationClip* _pNextClip{ nullptr };                     ///< 섞는 중이면 들어가는 반복 클립(아니면 nullptr)
        float32              _nextTime{ 0.0f };                         ///< 들어가는 클립의 유닛 시각(초)
        float32              _blendAlpha{ 0.0f };                       ///< 들어가는 클립의 섞임 가중치(0..1, 플레이어의 `getBlendAlpha`)
        Duration             _fade{};                                   ///< 섞기 길이(키의 일부 — 같이 시작한 유닛은 같은 가중치로 간다)
        uint8                _bAnchorRootMotion{ SW_FALSE };            ///< 루트 모션 본을 시작 위치에 고정하는지 나타낸다(키의 일부)
        SkinningMethod       _skinningMethod{ SkinningMethod::Linear }; ///< 유닛의 스키닝 방식(키의 일부 — 묶음 팔레트를 그 방식으로 싣는다)
    };

    /**
     * @struct AnimationCrowdShareInput
     * @brief 유닛 하나의 군중 가입 판정이 쓰는 읽기 결과입니다(`SkeletalMeshComponent::readCrowdShareInput`). 유닛끼리 독립이라 워커가 채우고, 가입은 게임 스레드가 성분 순서로 한다.
     */
    struct AnimationCrowdShareInput
    {
        AnimationSharedPoseRequest      _request{};
        shared_ptr<const AnimationClip> _clip;                   ///< `_request._pClip` 의 소유권이다. 나눌 수 없으면 비어 있다
        shared_ptr<const AnimationClip> _nextClip;               ///< `_request._pNextClip` 의 소유권이다(섞는 중일 때만)
        AnimationCrowdBucket*           _pKeptBucket{ nullptr }; ///< 그대로 남을 때 지난 프레임의 묶음이다. VAT 로 남으면 nullptr 이다
        uint8                           _bInCrowd{ SW_FALSE };   ///< 군중을 켰거나 쓰는 중이다. 아니면 가입을 판정하지 않는다
        uint8                           _bOwnTime{ SW_FALSE };   ///< 배속이 세계 시계와 다르다. 혼자 평가한다
        uint8                           _bKept{ SW_FALSE };      ///< 지난 프레임의 묶음 · VAT 에 그대로 남는다. 소유권을 받지 않아 `_clip` 이 비어 있다
        uint8                           _bVisible{ SW_FALSE };   ///< 그대로 남을 때 묶음이 보이는 멤버로 셀지다
    };

    /**
     * @struct AnimationCrowdSettings
     * @brief 군중 공유 설정입니다(데이터 `engine/animation/animation_crowd.xml`): `<AnimationCrowdSettings variations_per_clip="4" bucketKeep="2" vertex_animation_frames_per_second="15" />`.
     */
    REFLECT()
    struct SW_API AnimationCrowdSettings
    {
        REFLECT_BODY();

        PROPERTY( Name = "variations_per_clip", Required, Min = 1 )
        uint32 _variationsPerClip{ 4 }; ///< 클립 하나를 몇 개의 위상으로 나눌지 정한다(많을수록 덜 똑같아 보이지만 묶음과 평가가 늘어난다)
        PROPERTY( Name = "vertex_animation_frames_per_second", Required, Min = 0.001 )
        float32 _vertexAnimationFramesPerSecond{ 15.0f }; ///< VAT 를 베이크할 프레임 레이트
        PROPERTY( Name = "bucketKeep", Required, Min = 0.0, Units = s )
        Duration _bucketKeep{ Duration::fromSeconds( 2 ) }; ///< 멤버가 없는 묶음을 이 시간(초)이 지난 뒤 지운다(상태가 오가며 메시를 다시 만들지 않게 하려는 것이다)

        /** @brief 에셋 경로의 파일을 읽습니다(`ReflectedXMLFile::loadDesc` — LOD 표와 같은 리플렉션 읽기). */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /** @brief 기동이 읽어 둔 표(`EngineDefaultAssets::_animationCrowdSettings`)입니다. 못 읽으면 기동이 멈춘다. */
        [[nodiscard]] static const AnimationCrowdSettings& getLoaded( const EngineDefaultAssetsSubsystem& startup );
    };

    /**
     * @struct AnimationCrowdBucketKey
     * @brief 묶음의 키입니다. 포인터는 동일성만 봅니다(묶음이 소유권을 따로 가집니다).
     */
    struct AnimationCrowdBucketKey
    {
        static constexpr uint32 kPointerHashMultiplier = 1315423911u;

        const Skeleton*      _pSkeleton{ nullptr };
        IdentityToken        _skinDataID{}; ///< 스킨 원본의 내용 토큰(`Mesh::getContentID`) — 키가 들고 있어 지운 원본의 주소가 다른 원본과 같아 보이지 않는다
        const AnimationClip* _pClip{ nullptr };
        float32              _playRate{ 1.0f };
        uint32               _variation{ 0 };
        const AnimationClip* _pNextClip{ nullptr }; ///< 섞기 묶음이면 들어가는 클립(아니면 nullptr)
        Duration             _fade{};               ///< 섞기 묶음의 섞기 길이
        uint32               _blendStartFrame{ 0 }; ///< 섞기 묶음이 생긴 군중 프레임 — 같은 프레임에 같은 전이를 시작한 유닛만 같은 가중치다
        uint8                _bAnchorRootMotion{ SW_FALSE };
        SkinningMethod       _skinningMethod{ SkinningMethod::Linear }; ///< 멤버의 스키닝 방식 — 팔레트를 이 방식으로 싣는다(방식이 다른 유닛은 다른 묶음)

        bool operator==( const AnimationCrowdBucketKey& other ) const { return isSameState( other ) && _variation == other._variation; }
        /** @brief 변형 번호만 다르면 true 입니다(같은 상태). */
        bool isSameState( const AnimationCrowdBucketKey& other ) const { return isSameTransition( other ) && _blendStartFrame == other._blendStartFrame; }
        /** @brief 변형 번호와 섞기 시작 프레임만 다르면 true 입니다(같은 전이). */
        bool isSameTransition( const AnimationCrowdBucketKey& other ) const
        {
            const bool bSameBlend = _pNextClip == other._pNextClip && _fade == other._fade;
            return _pSkeleton == other._pSkeleton && _skinDataID == other._skinDataID && _pClip == other._pClip && _playRate == other._playRate &&
                   _bAnchorRootMotion == other._bAnchorRootMotion && _skinningMethod == other._skinningMethod && bSameBlend;
        }
        /** @brief 섞지 않는 요청 @p request 를 그 스켈레톤 · 스킨 원본으로 낸 유닛의 상태면 true 입니다(변형 번호는 보지 않는다). 토큰을 복사하지 않아 워커들이 함께 묻는다. */
        bool isRequestedState( const AnimationSharedPoseRequest& request, const Skeleton& skeleton, const IdentityToken& skinDataID ) const
        {
            const bool bNoBlend = _pNextClip == nullptr && request._pNextClip == nullptr;
            return bNoBlend && _pSkeleton == &skeleton && _skinDataID == skinDataID && _pClip == request._pClip && _playRate == request._playRate &&
                   _bAnchorRootMotion == request._bAnchorRootMotion && _skinningMethod == request._skinningMethod;
        }
        /** @brief 묶음 표의 해시입니다(`DefaultHash` 가 부른다). */
        size_t computeHash() const
        {
            size_t hash = reinterpret_cast<size_t>( _pSkeleton ) * kPointerHashMultiplier;
            hash        = static_cast<size_t>( RandomMix::deriveSeed( hash, _skinDataID.getKey() ) );
            hash        = static_cast<size_t>( RandomMix::deriveSeed( hash, reinterpret_cast<uint64>( _pClip ) ) );
            hash        = static_cast<size_t>( RandomMix::deriveSeed( hash, ( static_cast<uint64>( _variation ) * 2u + _bAnchorRootMotion ) * 2u + static_cast<uint32>( _skinningMethod ) ) );
            hash        = static_cast<size_t>( RandomMix::deriveSeed( hash, reinterpret_cast<uint64>( _pNextClip ) + static_cast<uint64>( _blendStartFrame ) ) );
            return hash;
        }
    };

    /**
     * @class AnimationCrowdBucket
     * @brief 같은 상태와 같은 위상의 유닛들이 나누는 포즈 하나와 렌더 메시 하나입니다. 군중(`AnimationCrowd`)이 소유합니다.
     */
    class SW_API AnimationCrowdBucket
    {
    public:
        /** @brief @p nextClip 이 있으면 섞기 묶음입니다(@p clip 에서 @p nextClip 으로). @p variationCount 는 클립 한 바퀴를 나눈 칸 수, @p clock 은 지금 군중 시계입니다. */
        AnimationCrowdBucket( AnimationCrowdBucketKey key, shared_ptr<const Skeleton> skeleton, shared_ptr<const AnimationClip> clip,
                              shared_ptr<const AnimationClip> nextClip, shared_ptr<Mesh> mesh, uint32 variationCount, float64 clock );
        AnimationCrowdBucket( const AnimationCrowdBucket& )            = delete;
        AnimationCrowdBucket& operator=( const AnimationCrowdBucket& ) = delete;

        /** @brief 군중 시계로 이번 프레임 시간을 정하고 포즈와 모델 공간을 만듭니다(워커). */
        void evaluate( float64 clock );
        /** @brief 이번 프레임 멤버 수를 비웁니다. */
        void beginFrame();
        /** @brief 이번 프레임 멤버로 셉니다. 보이는 멤버가 있는 묶음만 평가합니다. */
        void recordMember( bool bVisible );
        /** @brief 유닛이 이 묶음을 가리키기 시작하거나 그쳤음을 알립니다(가리키는 묶음은 지우지 않습니다). */
        void addReference() { ++_referenceCount; }
        void releaseReference();
        /** @brief 멤버와 참조가 없이 @p keep 이상 쉬었으면 true 입니다. 쓰는 유닛이 있으면 쉰 시간을 다시 잽니다(프레임 끝에 부른다). */
        bool updateIdle( float64 clock, Duration keep );
        /** @brief 새 섞기 묶음의 시작을 정합니다. @p clock 은 군중 시계, @p nextTime 은 들어가는 클립의 시각입니다. */
        void startBlend( float64 clock, float32 nextTime );
        /** @brief 섞기 가중치를 정합니다(멤버가 프레임마다 정한다). */
        void setBlendAlpha( float32 blendAlpha ) { _blendAlpha = blendAlpha; }

        const AnimationCrowdBucketKey&         getKey() const { return _key; }
        const shared_ptr<const AnimationClip>& getClip() const { return _clip; }
        const shared_ptr<const AnimationClip>& getNextClip() const { return _nextClip; }
        float64                                getBlendStartClock() const { return _blendStartClock; }
        float32                                getNextStartTime() const { return _nextStartTime; }
        float32                                getBlendAlpha() const { return _blendAlpha; }
        /** @brief 멤버의 스키닝 방식입니다(열쇠의 일부). 렌더 빌더가 묶음 팔레트를 이 방식으로 싣는다. */
        SkinningMethod getSkinningMethod() const { return _key._skinningMethod; }
        /** @brief 멤버가 그리는 메시(스킨 원본의 사본)입니다. */
        const shared_ptr<Mesh>& getMesh() const { return _mesh; }
        /** @brief 이 묶음의 스킨 칸입니다 — 멤버가 몇이든 결과 구간 하나 · 팔레트 하나다. */
        uint32                     getSkinSlot() const { return _skinSlot.get(); }
        AnimationSkinAllocationKey getSkinSlotKey() const { return _skinSlot.getKey(); }
        const Pose&                getLocalPose() const { return _localPose; }
        const vector<float4x4>&    getModelSpaceTransforms() const { return _listModelSpace; }
        /** @brief 섞기 묶음이면 true 입니다. */
        bool isBlend() const { return _nextClip != nullptr; }
        /** @brief 이번 프레임 멤버 중 보이는 수입니다(나눔, VAT 아님). */
        uint32 getVisibleMemberCount() const { return _visibleMemberCount; }
        /** @brief 이 묶음을 가리키는 유닛 수입니다(0 이고 오래 쉬면 지웁니다). */
        uint32 getReferenceCount() const { return _referenceCount; }
        /** @brief 포즈를 만든 횟수입니다(`evaluate`). 멤버가 본이 바뀌었는지 가르는 번호의 일부입니다(`SkeletalMeshComponent::getModelSpaceRevision`) — 보이는 멤버가 없어 쉰 프레임은 그대로다. */
        uint32 getPoseRevision() const { return _poseRevision; }

    private:
        /** @brief 군중 시계 @p clock 에서 이 묶음의 클립 시간을 반환합니다(섞기 묶음이면 나가는 클립). */
        float32 computeTime( float64 clock ) const;
        /** @brief 섞기 묶음의 들어가는 클립 시간입니다(시작한 시각부터 같은 속도로 흐른다). 섞기 묶음이 아니면 0 입니다. */
        float32 computeNextTime( float64 clock ) const;

    private:
        AnimationCrowdBucketKey _key;
        // 묶음은 지을 때 클립 · 스켈레톤으로 트랙 → 본 표를 짓는다 — 다시 읽힌 판을 따라가면 표가 어긋나므로 받은 판(스냅숏)을 쥔다. 다시 읽힌 뒤 드는 쪽은 새 판의 새 묶음을 받는다.
        shared_ptr<const Skeleton>      _skeleton;
        shared_ptr<const AnimationClip> _clip;
        shared_ptr<const AnimationClip> _nextClip; ///< 섞기 묶음의 들어가는 클립(아니면 nullptr)
        shared_ptr<Mesh>                _mesh;
        AnimationSkinAllocation         _skinSlot;
        vector<optional<uint32>>        _listTrackToBone;
        vector<optional<uint32>>        _listNextTrackToBone;
        Pose                            _localPose;
        Pose                            _nextPose;
        Pose                            _scratchTrackPose;
        vector<float4x4>                _listModelSpace;
        float64                         _idleStartTime;
        float64                         _variationSpan;   ///< 변형 한 구간의 시간 폭이다(클립 길이 / 구간 수)
        float64                         _blendStartClock; ///< 섞기 묶음이 생긴 군중 시계
        float32                         _nextStartTime;   ///< 섞기 묶음이 생길 때 들어가는 클립의 시각
        float32                         _blendAlpha;
        uint32                          _memberCount;
        uint32                          _visibleMemberCount;
        uint32                          _referenceCount;
        uint32                          _poseRevision; ///< `evaluate` 가 포즈를 만든 횟수
    };

    /**
     * @class AnimationCrowd
     * @brief 묶음, VAT 메시 캐시와 군중 시계입니다. `AnimationSubsystem` 이 하나 보관하고 평가 안에서 부릅니다(게임 스레드이며, 묶음 평가는 워커).
     */
    class SW_API AnimationCrowd
    {
    public:
        AnimationCrowd();
        ~AnimationCrowd();
        AnimationCrowd( const AnimationCrowd& )            = delete;
        AnimationCrowd& operator=( const AnimationCrowd& ) = delete;

        /** @brief 설정을 정합니다. */
        void setSettings( const AnimationCrowdSettings& settings ) { _settings = settings; }

        /** @brief 프레임을 엽니다. 시계를 진행시키고 묶음의 이번 프레임 멤버 수를 비웁니다. */
        void beginFrame( float32 deltaSeconds );
        /**
         * @brief 요청에 맞는 묶음을 찾거나 만듭니다. @p pCurrent 가 같은 상태(변형만 다름)면 그대로 둡니다. 시간이 같이 흐르므로 위상이 어긋나지 않습니다.
         * @return 묶음(소유는 군중). 스킨 원본이 없거나 클립 길이가 0 이면 nullptr 입니다.
         */
        AnimationCrowdBucket* joinBucket( AnimationCrowdBucket* pCurrent, const AnimationSharedPoseRequest& request, const shared_ptr<const Skeleton>& skeleton,
                                          const shared_ptr<Mesh>& sourceMesh, const shared_ptr<const AnimationClip>& clip );
        /**
         * @brief 반복 클립 둘 사이를 섞는 유닛이 섞기 묶음에 듭니다(@p request 의 `_pNextClip`). 같은 출발 상태 · 칸에서 같은 프레임에 같은 전이를 시작한 유닛이 한 묶음입니다.
         * @details @p pCurrent 가 같은 전이의 섞기 묶음이면 그대로 둔다. 출발 칸은 @p pCurrent 가 같은 출발 상태의 묶음이면 그 칸(보이던 포즈에서 이어 간다), 아니면
         *          유닛 시각에 가까운 칸이다. 가중치는 멤버가 프레임마다 정한다. 섞기가 끝나면 유닛은 들어간 클립의 묶음으로 간다(반 칸 안쪽 시각 차이).
         * @return 묶음(소유는 군중). 클립 · 스킨 원본이 없거나 길이가 0 이면 nullptr 입니다.
         */
        AnimationCrowdBucket* joinBlendBucket( AnimationCrowdBucket* pCurrent, const AnimationSharedPoseRequest& request, const shared_ptr<const Skeleton>& skeleton,
                                               const shared_ptr<Mesh>& sourceMesh, const shared_ptr<const AnimationClip>& clip,
                                               const shared_ptr<const AnimationClip>& nextClip );
        /**
         * @brief 리더 포즈를 따르는 유닛(옷 · 머리 부품)이 리더 묶음과 같은 클립 · 변형 칸의 묶음에 듭니다. 스켈레톤과 스킨 원본만 따르는 유닛의 것입니다.
         * @details 리더 포즈가 클립 하나이므로 그 포즈를 본 이름으로 옮긴 결과(`LeaderBoneMap::copyPose`)와 같은 클립을 같은 시각에 자기 스켈레톤으로
         *          샘플한 결과가 같다. 그래서 부품도 묶음 하나 · 결과 구간 하나를 나눈다.
         * @return 묶음(소유는 군중). 스켈레톤이나 스킨 원본이 없으면 nullptr 입니다.
         */
        AnimationCrowdBucket* joinFollowerBucket( AnimationCrowdBucket* pCurrent, const AnimationCrowdBucket& leaderBucket, const shared_ptr<const Skeleton>& skeleton,
                                                  const shared_ptr<Mesh>& sourceMesh, SkinningMethod skinningMethod );
        /** @brief 이번 프레임 보이는 멤버가 있는 묶음을 평가합니다(`EngineThreadAccess::parallelFor`). */
        void evaluateBuckets();
        /** @brief 프레임을 닫습니다. 멤버와 참조가 없고 오래 쉰 묶음을 지웁니다. */
        void endFrame();

        /**
         * @brief 스킨 원본, 스켈레톤, 클립의 VAT 메시입니다. 쿠킹본(`<메시 경로>.<클립>.vat`, 배포본의 팩)이 있으면 읽고, 없으면 처음 쓸 때 베이크합니다
         *        (`MeshVertexAnimationBaker`. 쿠커와 같은 함수입니다). 아직 준비되지 않았거나 베이크하지 못하면 nullptr 입니다 — 유닛은 그동안 묶음 포즈로 그린다.
         * @details 같은 (원본, 클립)을 쓰는 먼 캐릭터가 모두 이 메시 하나를 그려 한 배치가 된다. 읽기 · 베이크(프레임 × 정점)는 워커가 하고 게임 스레드는 끝난 결과만 받는다 —
         *          처음 멀어진 군중이 그 프레임을 멈추지 않는다(언리얼이 준비되지 않은 자원 대신 다음 단계를 그리는 자리). 결정적 실행이면 그 자리에서 끝낸다.
         * @param skinningMethod 유닛의 스키닝 방식입니다. VAT 는 선형으로 굽으므로 `DualQuaternion` 이면 늘 nullptr 이다(넘어가면 관절 모양이 바뀐다).
         * @param meshPath 스킨 원본의 메시 경로(`.mesh`)입니다. 쿠킹본 이름을 만드는 데 씁니다. 비었으면 베이크만 합니다.
         */
        shared_ptr<Mesh> getOrCreateVertexAnimationMesh( const shared_ptr<Mesh>& sourceMesh, const shared_ptr<const Skeleton>& skeleton, const shared_ptr<const AnimationClip>& clip,
                                                         bool bAnchorRootMotion, SkinningMethod skinningMethod, string_view meshPath );

        /**
         * @brief 셰이더로 보내는 VAT 시계(초)입니다 — 군중 시계를 @p rolloverSeconds 주기로 접은 값입니다(`Duration::wrap`, 감사 C-12).
         * @details 렌더 스냅샷(`GPUSceneSnapshot::_vertexAnimationTime`)과 유닛의 VAT 오프셋(`SkeletalMeshComponent`)이 같은 이 값으로 잰다 — 한쪽만 접으면 둘의 합이 클립 시각이 아니다.
         */
        float32 getShaderClock( Duration rolloverSeconds ) const { return Duration::fromSeconds( _clock ).wrap( rolloverSeconds ).toSecondsFloat32(); }
        /** @brief 묶음 목록입니다(렌더 빌더가 멤버 있는 묶음의 팔레트를 싣습니다). */
        const vector<unique_ptr<AnimationCrowdBucket>>& getBuckets() const { return _listBucket; }
        /** @brief 지난 `evaluateBuckets` 가 평가한 묶음 수입니다. */
        uint32 getEvaluatedBucketCount() const { return _evaluatedBucketCount; }
        /** @brief 모두 비웁니다(묶음을 가리키는 유닛이 없을 때, 시스템이 종료할 때 부릅니다). 굽는 중인 VAT 는 끝나기를 기다린다. */
        void clear();

    private:
        /** @brief VAT 하나의 읽기 · 베이크 일입니다. 워커는 여기 든 사본 · 공유 자원만 읽고 결과를 제 칸에 쓴다(원본 메시를 다시 읽어도 겹치지 않는다). */
        struct VertexAnimationBake
        {
            shared_ptr<Mesh>                _skinMesh; ///< 스킨이 든 원본의 사본(게임 스레드가 뜬다)
            shared_ptr<const Skeleton>      _skeleton;
            shared_ptr<const AnimationClip> _clip;
            shared_ptr<Mesh>                _mesh; ///< 워커가 짓는 VAT 메시. 태스크가 끝난 뒤 게임 스레드가 읽고, 굽지 못했으면 nullptr
            string                          _cookedPath;
            TaskHandle                      _task;
            float32                         _framesPerSecond{ 0.0f };
            uint8                           _bAnchorRootMotion{ SW_FALSE };

            void run();
        };
        /** @brief VAT 메시 하나입니다. 키가 가리키는 스켈레톤 · 클립을 함께 들어 지운 자원의 주소가 다른 자원의 키로 다시 쓰이지 않는다. */
        struct VertexAnimationEntry
        {
            shared_ptr<const Skeleton>      _skeleton;
            shared_ptr<const AnimationClip> _clip;
            shared_ptr<Mesh>                _mesh; ///< 끝났고 성공했을 때만 있다
            unique_ptr<VertexAnimationBake> _bake; ///< 굽는 중일 때만 있다
        };
        /** @brief 끝난 일이 지은 VAT 메시를 받고 일을 놓습니다(게임 스레드). */
        static void finishVertexAnimation( VertexAnimationEntry& inoutEntry );
        /** @brief 굽는 중인 일이 끝나기를 기다립니다(게임 스레드 — 비우기 · 해제). */
        void waitForVertexAnimations();
        /** @brief 클립 한 바퀴 안에서 유닛 시간에 가장 가까운 변형 구간을 고릅니다. */
        uint32 selectVariation( const AnimationSharedPoseRequest& request, Duration duration ) const;
        /** @brief 키의 묶음을 찾고, 없으면 스킨 원본의 사본 메시로 만듭니다. 새로 만들었으면 @p outbCreated 가 true 입니다(부르는 쪽이 같은 키를 한 번 더 찾지 않는다). */
        AnimationCrowdBucket* getOrCreateBucket( const AnimationCrowdBucketKey& key, const shared_ptr<const Skeleton>& skeleton, const shared_ptr<const AnimationClip>& clip,
                                                 const shared_ptr<const AnimationClip>& nextClip, const shared_ptr<Mesh>& sourceMesh, bool& outbCreated );

    private:
        AnimationCrowdSettings                                        _settings;
        vector<unique_ptr<AnimationCrowdBucket>>                      _listBucket;
        unordered_map<AnimationCrowdBucketKey, AnimationCrowdBucket*> _mapBucket;
        vector<AnimationCrowdBucket*>                                 _listScratchEvaluate;
        unordered_map<AnimationCrowdBucketKey, VertexAnimationEntry>  _mapVertexAnimation;
        TaskGroupHandle                                               _vertexAnimationTaskGroup; ///< VAT 읽기 · 베이크 태스크
        float64                                                       _clock;                    ///< 군중 시계(초). 셰이더로는 접어 보낸다(`getShaderClock`)
        uint32                                                        _frameIndex;               ///< `beginFrame` 마다 오른다(섞기 묶음의 시작 프레임)
        uint32                                                        _evaluatedBucketCount;
    };
} // namespace sw
