#include "pch.h"

#include "Engine/Animation/Component/PlanarSkinComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/fixed_string.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Codec/IAnimationCodec.h"
#include "Engine/Animation/Component/SkeletalAnimatorComponent.h"
#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

namespace sw
{
    namespace
    {
        struct PlanarSkinComponentInternal
        {
            static constexpr float32 kSampleRate = 30.0f;

            static hashed_string getClipName() { return hashed_string( "Sway" ); }
            static hashed_string getReactionClipName() { return hashed_string( "React" ); }
        };
    } // namespace

    PlanarSkinComponent::PlanarSkinComponent( GameObject& owner )
        : Component{ owner }
    {
    }

    void PlanarSkinComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        SkeletalMeshComponent* const     pMesh     = getOwner().getComponent<SkeletalMeshComponent>();
        SkeletalAnimatorComponent* const pAnimator = getOwner().getComponent<SkeletalAnimatorComponent>();
        if ( pMesh == nullptr || pAnimator == nullptr )
        {
            SW_LOG_ERROR_ID( "PlanarSkin.MissingComponent", "'%#': planar skin needs a skeletal mesh and a skeletal animator on its object", getOwnerName().c_str() );
            return;
        }
        shared_ptr<Skeleton>      skeleton = makeSkeleton( _size._y, _boneCount );
        shared_ptr<Mesh>          mesh     = makeMesh( _size, _boneCount, _segmentsPerBone );
        shared_ptr<AnimationClip> clip     = skeleton != nullptr ? makeClip( *skeleton, _listKey, _boneDelay ) : nullptr;
        if ( mesh == nullptr || clip == nullptr )
        {
            SW_LOG_ERROR_ID( "PlanarSkin.BuildFailed", "'%#': planar skin needs a positive size, 2..32 bones and at least two keys ending after time 0", getOwnerName().c_str() );
            return;
        }
        shared_ptr<AnimationClip> reactionClip = _listReactionKey.empty() ? nullptr : makeClip( *skeleton, _listReactionKey, _boneDelay );
        if ( _listReactionKey.empty() == false && reactionClip == nullptr )
            SW_LOG_ERROR_ID( "PlanarSkin.ReactionBuildFailed", "'%#': planar skin reaction needs at least two keys ending after time 0", getOwnerName().c_str() );
        _reactionLength    = reactionClip != nullptr ? _listReactionKey.back()._time : 0.0f;
        _reactionRemaining = 0.0f;
        if ( reactionClip != nullptr )
            pAnimator->setClip( PlanarSkinComponentInternal::getReactionClipName(), std::move( reactionClip ) );
        pMesh->resolveRenderAssets(); // 먼저 풀어 두어야 뒤의 해석이 지은 메시를 기본 도형으로 덮지 않는다
        pMesh->setSkeleton( std::move( skeleton ) );
        pMesh->setSkinSourceMesh( std::move( mesh ) );
        const hashed_string name = PlanarSkinComponentInternal::getClipName();
        pAnimator->setClip( name, std::move( clip ) );
        if ( pAnimator->getCurrentStateName() != name )    // 되살린 애니메이터는 `setClip` 이 저장한 시각에서 이미 잇는다
            (void)pAnimator->play( name, LoopMode::Loop ); // 못 틀면 애니메이터가 오류를 남긴다
    }

    void PlanarSkinComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _reactionRemaining <= 0.0f )
            return;
        _reactionRemaining -= context.getDeltaTime().count();
        SkeletalAnimatorComponent* const pAnimator = getOwner().getComponent<SkeletalAnimatorComponent>();
        if ( _reactionRemaining <= 0.0f && pAnimator != nullptr )
            (void)pAnimator->play( PlanarSkinComponentInternal::getClipName(), LoopMode::Loop ); // 못 틀면 애니메이터가 오류를 남긴다
    }

    void PlanarSkinComponent::playReaction()
    {
        SkeletalAnimatorComponent* const pAnimator = getOwner().getComponent<SkeletalAnimatorComponent>();
        if ( _reactionLength <= 0.0f || pAnimator == nullptr )
            return;
        _reactionRemaining = _reactionLength;
        (void)pAnimator->play( PlanarSkinComponentInternal::getReactionClipName(), LoopMode::Once ); // 못 틀면 애니메이터가 오류를 남긴다
    }

    float32 PlanarSkinComponent::computeTipOffsetX() const
    {
        const SkeletalMeshComponent* const pMesh = getOwner().getComponent<SkeletalMeshComponent>();
        if ( pMesh == nullptr || pMesh->getModelSpaceTransforms().empty() )
            return 0.0f;
        return pMesh->getModelSpaceTransforms().back().getTranslation()._x;
    }

    shared_ptr<Skeleton> PlanarSkinComponent::makeSkeleton( float32 height, uint32 boneCount )
    {
        const bool bBoneCountValid = 2 <= boneCount && boneCount <= kMaxBoneCount;
        if ( height <= 0.0f || bBoneCountValid == false )
            return nullptr;
        shared_ptr<Skeleton> skeleton = sw::make_shared<Skeleton>();
        const float32        length   = height / static_cast<float32>( boneCount );
        for ( uint32 bone = 0; bone < boneCount; ++bone )
        {
            BoneTransform reference{};
            reference._translation = float3{ 0.0f, bone == 0 ? 0.0f : length, 0.0f };
            fixed_string<constant::buffer::kMax256> boneName;
            formatstring( boneName, "Bone%#", bone );
            if ( skeleton->addBone( hashed_string( boneName.c_str() ), static_cast<int32>( bone ) - 1, reference ).has_value() == false )
                return nullptr;
        }
        return skeleton;
    }

    shared_ptr<Mesh> PlanarSkinComponent::makeMesh( const float2& size, uint32 boneCount, uint32 segmentsPerBone )
    {
        const bool bSizeValid      = size._x > 0.0f && size._y > 0.0f;
        const bool bBoneCountValid = 2 <= boneCount && boneCount <= kMaxBoneCount;
        const bool bGridValid      = bBoneCountValid && segmentsPerBone > 0;
        if ( bSizeValid == false || bGridValid == false )
            return nullptr;
        const uint32  rowCount  = boneCount * segmentsPerBone;
        const float32 rowHeight = size._y / static_cast<float32>( rowCount );
        const float3  normal{ 0.0f, 0.0f, -1.0f };

        vector<MeshVertex>     listVertex;
        vector<MeshSkinVertex> listSkin;
        listVertex.reserve( static_cast<size_t>( rowCount ) * 6 );
        listSkin.reserve( static_cast<size_t>( rowCount ) * 6 );
        const auto appendVertex = [&]( float32 side, uint32 row )
        {
            const float32 heightRatio = static_cast<float32>( row ) / static_cast<float32>( rowCount );
            listVertex.push_back( MeshVertex::make( float3{ side * size._x * 0.5f, static_cast<float32>( row ) * rowHeight, 0.0f }, normal,
                                                    float2{ side * 0.5f + 0.5f, 1.0f - heightRatio } ) );
            const uint32   lower       = MathUtil::min( row / segmentsPerBone, boneCount - 1 );
            const uint32   upper       = MathUtil::min( lower + 1, boneCount - 1 );
            const float32  blend       = static_cast<float32>( row ) / static_cast<float32>( segmentsPerBone ) - static_cast<float32>( lower );
            const float32  upperWeight = upper != lower ? blend : 0.0f;
            MeshSkinVertex skin;
            skin._arrJoint[0]  = static_cast<uint16>( lower );
            skin._arrJoint[1]  = static_cast<uint16>( upper );
            skin._arrWeight[0] = 1.0f - upperWeight;
            skin._arrWeight[1] = upperWeight;
            listSkin.push_back( skin );
        };
        for ( uint32 row = 0; row < rowCount; ++row )
        {
            // 앞면이 -Z(2D 카메라 쪽)가 되게 감는다 — 왼아래, 왼위, 오른위 / 왼아래, 오른위, 오른아래.
            appendVertex( -1.0f, row );
            appendVertex( -1.0f, row + 1 );
            appendVertex( 1.0f, row + 1 );
            appendVertex( -1.0f, row );
            appendVertex( 1.0f, row + 1 );
            appendVertex( 1.0f, row );
        }

        shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
        mesh->setVertices( std::move( listVertex ) );
        const float32   boneLength = size._y / static_cast<float32>( boneCount );
        MeshSkinBinding binding{};
        binding._listInverseBind.reserve( boneCount );
        for ( uint32 bone = 0; bone < boneCount; ++bone )
        {
            binding._listInverseBind.push_back( float4x4::makeTranslation( float3{ 0.0f, -boneLength * static_cast<float32>( bone ), 0.0f } ) );
        }
        return mesh->setSkin( std::move( listSkin ), std::move( binding ) ) ? mesh : nullptr; // 지면 setSkin 이 까닭을 남겼다
    }

    float32 PlanarSkinComponent::sampleSway( const vector<PlanarSkinKey>& listKey, float32 time )
    {
        if ( listKey.empty() )
            return 0.0f;
        const float32 length = listKey.back()._time;
        if ( length > 0.0f )
        {
            time = MathUtil::fmod( time, length );
            if ( time < 0.0f )
                time += length;
        }
        if ( time <= listKey.front()._time )
            return listKey.front()._sway;
        for ( size_t index = 1; index < listKey.size(); ++index )
        {
            const PlanarSkinKey& next = listKey[index];
            if ( time > next._time )
                continue;
            const PlanarSkinKey& previous = listKey[index - 1];
            const float32        span     = next._time - previous._time;
            const float32        alpha    = span > 0.0f ? ( time - previous._time ) / span : 1.0f;
            return previous._sway + ( next._sway - previous._sway ) * alpha;
        }
        return listKey.back()._sway;
    }

    shared_ptr<AnimationClip> PlanarSkinComponent::makeClip( const Skeleton& skeleton, const vector<PlanarSkinKey>& listKey, Duration boneDelay )
    {
        const IAnimationCodec* const pCodec     = AnimationCodecRegistry::findCodec( AnimationCodecID::Raw );
        const bool                   bKeysValid = listKey.size() >= 2 && listKey.back()._time > 0.0f;
        if ( bKeysValid == false || pCodec == nullptr )
            return nullptr;
        AnimationRawClip raw;
        raw._sampleRate        = PlanarSkinComponentInternal::kSampleRate;
        raw._sampleCount       = MathUtil::roundToInt<uint32>( listKey.back()._time * raw._sampleRate ) + 1u;
        const uint32 boneCount = skeleton.getBoneCount();
        for ( uint32 bone = 0; bone < boneCount; ++bone )
        {
            raw._listTrackName.push_back( skeleton.getBone( bone )._name );
            raw._listTrackParent.push_back( skeleton.getBone( bone )._parentIndex );
        }
        raw._listSample.reserve( static_cast<size_t>( raw._sampleCount ) * boneCount );
        for ( uint32 sample = 0; sample < raw._sampleCount; ++sample )
        {
            const float32 time = static_cast<float32>( sample ) / raw._sampleRate;
            for ( uint32 bone = 0; bone < boneCount; ++bone )
            {
                BoneTransform transform = skeleton.getBone( bone )._referencePose;
                if ( bone > 0 )
                {
                    const float32 degrees = sampleSway( listKey, time - boneDelay.toSecondsFloat32() * static_cast<float32>( bone - 1 ) );
                    transform._rotation   = quaternion::makeFromAxisAngle( float3{ 0.0f, 0.0f, 1.0f }, MathUtil::toRadian( degrees ) );
                }
                raw._listSample.push_back( transform );
            }
        }
        shared_ptr<AnimationClip> clip = sw::make_shared<AnimationClip>();
        clip->setName( PlanarSkinComponentInternal::getClipName() );
        clip->setDefaultLoopMode( LoopMode::Loop );
        return clip->compressFrom( raw, *pCodec, AnimationCodecSettings{}, nullptr ) ? clip : nullptr;
    }
} // namespace sw
