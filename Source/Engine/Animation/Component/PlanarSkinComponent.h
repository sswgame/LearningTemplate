/**
 * @file PlanarSkinComponent.h
 * @brief 2D 골격 메시입니다. 세로 본 사슬에 묶은 평면 격자를 데이터(크기 · 본 수 · 흔들림 키)로 지어 같은 오브젝트의 스켈레탈 메시 · 애니메이터에 겁니다(깃발 · 덩굴 · 촉수 · 인물 일러스트).
 *        반응 키가 있으면 `playReaction()` 이 그 흔들림을 한 번 틀고 대기 반복으로 돌아옵니다.
 * @details 유니티 2D Animation 의 `SpriteSkin` 자리다. 스켈레톤 · 스킨 메시 · 클립을 짓기만 하고 재생 · 스키닝 · 그리기는 3D 와 같은 길을 탄다.
 *          오브젝트의 컴포넌트 차례는 `SkeletalMeshComponent`, `SkeletalAnimatorComponent`(`_bPlayOnBegin=false`), 이 컴포넌트다 — 애니메이터가 시작에서 비운 뒤에 클립을 건다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/Duration.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AnimationClip;
    class Mesh;
    class Skeleton;

    /** @brief 흔들림 키 하나입니다. 키 사이는 선형입니다. */
    REFLECT()
    struct SW_API PlanarSkinKey
    {
        REFLECT_BODY();

        PROPERTY( Units = s, Tooltip = "Clip time of the key" )
        float32 _time{ 0.0f };
        PROPERTY( Tooltip = "Rotation about Z of each joint above the root at this key, in degrees" )
        float32 _sway{ 0.0f };
    };

    /** @class PlanarSkinComponent @brief 2D 골격 메시입니다. 파일 머리말 참고. */
    REFLECT( Category = "Animation 2D", DisplayName = "Planar Skin", Tooltip = "Builds a flat mesh skinned to a vertical bone chain and plays its sway on the sibling skeletal mesh", Meta = "Icon=Skeleton" )
    class SW_API PlanarSkinComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( PlanarSkinComponent );

        static constexpr uint32    kMaxBoneCount = 32;
        static constexpr TickGroup kTickGroup    = TickGroup::PrePhysics;

        explicit PlanarSkinComponent( GameObject& owner );
        ~PlanarSkinComponent() override = default;

        void onBeginPlay() override;
        /** @brief 반응이 끝나면 대기 흔들림을 다시 반복합니다. */
        void onTick( TickContext& context ) override;
        /** @brief 반응 흔들림을 처음부터 한 번 틉니다(터치 · 피격). 반응 키가 없으면 아무 일도 없습니다. */
        void playReaction();
        /** @brief 짓는 것은 시작 때 한 번이라 되돌릴 실행 상태가 없습니다. */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override { return SpawnStateReset::Reset; } // shortcut: 풀에서 다시 꺼낸 것은 멈춰 있다, 풀에 넣는 배치가 생기면 다시 튼다

        /** @brief 사슬 끝 본이 쉬는 자세에서 좌우로 벗어난 거리입니다(감시 값). 흔들리지 않으면 0 입니다. */
        FUNCTION( Watch = "PlanarSkin.TipOffsetX", Tooltip = "Sideways offset of the chain's last bone from its rest position" )
        float32 computeTipOffsetX() const;

    private:
        /** @brief 원점에서 +Y 로 @p height 를 @p boneCount 마디로 나눈 본 사슬입니다. 지을 수 없으면 nullptr 입니다. */
        FUNCTION( TestCallable )
        static shared_ptr<Skeleton> makeSkeleton( float32 height, uint32 boneCount );
        /** @brief 밑변 가운데가 원점인 XY 평면 격자(앞면은 -Z)를 짓고 정점을 높이에 따라 이웃 두 본에 묶습니다. 지을 수 없으면 nullptr 입니다. */
        FUNCTION( TestCallable )
        static shared_ptr<Mesh> makeMesh( const float2& size, uint32 boneCount, uint32 segmentsPerBone );
        /** @brief 키를 30 Hz 로 뽑아 클립을 짓습니다. 본마다 @p boneDelay 씩 늦게 따라온다. 키가 둘보다 적거나 길이가 0 이면 nullptr 입니다. */
        FUNCTION( TestCallable )
        static shared_ptr<AnimationClip> makeClip( const Skeleton& skeleton, const vector<PlanarSkinKey>& listKey, Duration boneDelay );
        /** @brief @p time 의 각(도)입니다. 시각은 마지막 키 시각으로 감습니다. */
        FUNCTION( TestCallable )
        static float32 sampleSway( const vector<PlanarSkinKey>& listKey, float32 time );

    private:
        PROPERTY( Category = "Planar Skin", DisplayName = "Size", Tooltip = "Width and height of the flat mesh" )
        float2 _size{ 1.0f, 2.0f };
        PROPERTY( Category = "Planar Skin", DisplayName = "Bone Count", Min = 2, Max = 32, Tooltip = "Bones in the vertical chain; the first one is the fixed root" )
        uint32 _boneCount{ 4 };
        PROPERTY( Category = "Planar Skin", DisplayName = "Segments Per Bone", Min = 1, Max = 16, Tooltip = "Grid rows per bone" )
        uint32 _segmentsPerBone{ 3 };
        PROPERTY( Category = "Planar Skin", DisplayName = "Bone Delay", Min = 0.0, Units = s, Tooltip = "Each bone follows the one below this much later" )
        Duration _boneDelay{ Duration::fromMilliseconds( 150 ) };
        PROPERTY( Category = "Planar Skin", DisplayName = "Keys", Tooltip = "Sway keys in time order; the last key time is the loop length" )
        vector<PlanarSkinKey> _listKey{};
        PROPERTY( Category = "Planar Skin", DisplayName = "Reaction Keys", Tooltip = "Sway keys played once by playReaction(); the last key time is the reaction length. Empty means no reaction" )
        vector<PlanarSkinKey> _listReactionKey{};
        PROPERTY( NoSave )
        float32 _reactionLength{ 0.0f }; ///< 지은 반응 클립의 길이(초). 0 이면 반응이 없다
        PROPERTY( NoSave )
        float32 _reactionRemaining{ 0.0f };
    };
} // namespace sw
