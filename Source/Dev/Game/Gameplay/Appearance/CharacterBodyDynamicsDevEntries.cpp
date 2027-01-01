#include "pch.h"

#include "Core/Math/OrientationUtil.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Animation/Rig/RigInstance.h"
#include "Engine/Animation/Rig/RigJiggleNode.h"
#include "Engine/Animation/Rig/RigNode.h"
#include "Engine/Animation/Rig/RigSpringChain.h"
#include "Engine/World/Character/Fit/CharacterSurfaceState.h"
#include "Engine/World/Character/Hit/CharacterHitResult.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectEvents.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CharacterBodyProfileCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterSurfaceBinding.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterBodyDynamicsComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/ResolvedAppearance.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/SkinLayerBakeBinding.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kCharacterBodyDynamicsField{};
        template <>
        constexpr PrivateField<&CharacterBodyDynamicsComponent::_listFluid> kCharacterBodyDynamicsField<struct Fluid>{};
        template <>
        constexpr PrivateField<&RigSpringChain::_listPosition> kCharacterBodyDynamicsField<struct JiggleParticle>{};
        template <>
        constexpr PrivateField<&RigSpringChain::_listAnimated> kCharacterBodyDynamicsField<struct JiggleAnimated>{};

        constexpr float32 kTestHitDamage = 10.0f;
    } // namespace

    /**
     * @struct CharacterBodyDynamicsDevEntries
     * @brief `CharacterBodyDynamicsComponent` 의 개발 명령 · 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct CharacterBodyDynamicsDevEntries final : DevEntryExtension<CharacterBodyDynamicsDevEntries, CharacterBodyDynamicsComponent>
    {
        REFLECT_BODY();

        /**
         * @brief 이 오브젝트의 발에서 @p height 위, 진행 방향의 오른쪽으로 @p side 를 @p yawDegrees 방향(0 = +Z)으로 지나는 맞음 하나를 실제 배달 길(`CharacterHitResult::deliverHit`)로 보냅니다. 시나리오 · 편집 확인용입니다.
         */
        [[nodiscard]] FUNCTION( DevCommand = "surface.hit", Tooltip = "Deliver a test hit at a height, travelling along a yaw, so it paints wound, blood and clothing tear" )
        bool deliverTestHit( float32 height, float32 yawDegrees, float32 side )
        {
            GameObject&           owner  = getTarget().getOwner();
            const SceneComponent* pScene = owner.getPrimarySceneComponent();
            if ( pScene == nullptr )
                return false;
            const float32 yaw = yawDegrees * MathUtil::kDegreeToRadian;
            HitInfo       hit;
            hit._direction = OrientationUtil::computeForward( yaw );
            hit._normal    = -hit._direction;
            hit._point     = pScene->getWorldPosition() + OrientationUtil::computeRight( yaw ) * side + float3{ 0.0f, height, 0.0f };
            hit._damage    = kTestHitDamage;
            CharacterHitResult::deliverHit( owner, hit );
            return true;
        }
        /** @brief 지글 노드 끝 입자가 애니메이션 자세에서 벗어난 가장 큰 거리(m)입니다(감시 값). */
        FUNCTION( Watch = "Body.JiggleDisplacement", Tooltip = "Largest distance (m) a jiggle tip is away from its animated pose" )
        float32 computeJiggleDisplacement() const
        {
            const PoseModifierComponent* pModifier = getTarget().getOwner().getComponent<PoseModifierComponent>();
            if ( pModifier == nullptr || pModifier->isRigReady() == false )
                return 0.0f;
            float32            largest  = 0.0f;
            const RigInstance& instance = pModifier->getRigInstance();
            for ( uint32 nodeIndex = 0; nodeIndex < instance.getNodeCount(); ++nodeIndex )
            {
                const RigNode& node = instance.getNode( nodeIndex );
                if ( node.getTypeName().view() != RigJiggleNode::kTypeName )
                    continue;
                const RigSpringChain& chain        = static_cast<const RigJiggleNode&>( node ).getChain();
                const vector<float3>& listParticle = kCharacterBodyDynamicsField<JiggleParticle>.read( chain );
                const vector<float3>& listAnimated = kCharacterBodyDynamicsField<JiggleAnimated>.read( chain );
                if ( listParticle.empty() || listParticle.size() != listAnimated.size() )
                    continue;
                largest = MathUtil::max( largest, ( listParticle.back() - listAnimated.back() ).getLength() );
            }
            return largest;
        }
        /** @brief 체액 채널 마스크의 가장 큰 값입니다(감시 값 — 울면 오르고 마르면 내린다). */
        FUNCTION( Watch = "Body.FluidWetness", Tooltip = "Largest tear / saliva mask value on the target" )
        float32 computeFluidWetness() const
        {
            const CharacterAppearanceComponent* pAppearance = getTarget().getOwner().getComponent<CharacterAppearanceComponent>();
            const AppearanceDatabase*           pDatabase   = pAppearance != nullptr ? pAppearance->findDatabase() : nullptr;
            if ( pDatabase == nullptr || pAppearance->surface().isActive() == false )
                return 0.0f;
            const CharacterBodyProfileDef* pProfile = pDatabase->getBodyProfiles().findProfile( pAppearance->getResolvedAppearance()._bodyProfile );
            if ( pProfile == nullptr )
                return 0.0f;
            const CharacterSurfaceState& surface = pAppearance->surface().getState();
            float32                      largest = 0.0f;
            for ( const BodyFluidDef& fluid : pProfile->_listFluid )
            {
                for ( uint32 part = 0; part < surface.getPartCount(); ++part )
                {
                    const SurfaceMask* pMask = surface.findMask( part, fluid._channel );
                    if ( pMask == nullptr )
                        continue;
                    for ( size_t index = 0; index < pMask->getTexelCount(); ++index )
                    {
                        largest = MathUtil::max( largest, pMask->getTexel( index ) );
                    }
                }
            }
            return largest;
        }
        /** @brief 피부 층 번짐의 가장 큰 묽음(0..1)입니다(감시 값 — 눈물 길 아래 마스카라가 묽어진다). */
        FUNCTION( Watch = "Body.SmearDilution", Tooltip = "Largest makeup smear dilution (0..1) on the target" )
        float32 computeMaxSmearDilution() const
        {
            float32 largest = 0.0f;
            for ( const SkinLayerSmearState& smear : getTarget().getSmearStates() )
            {
                const uint32  resolution = smear.getResolution();
                const float32 last       = resolution > 1u ? static_cast<float32>( resolution - 1u ) : 1.0f;
                for ( uint32 y = 0; y < resolution; ++y )
                {
                    for ( uint32 x = 0; x < resolution; ++x )
                    {
                        largest = MathUtil::max( largest, smear.sampleDilution( float2{ static_cast<float32>( x ) / last, static_cast<float32>( y ) / last } ) );
                    }
                }
            }
            return largest;
        }
        /** @brief 지금 방울 · 가닥을 내는 체액 효과 수입니다(감시 값 — 눈물이 턱에 닿으면 방울, 침 방아쇠가 켜진 동안 가닥). */
        FUNCTION( Watch = "Body.FluidEffects", Tooltip = "Tear drip / saliva strand effects emitting on the target" )
        float32 computeActiveFluidEffects() const
        {
            float32 count = 0.0f;
            for ( const auto& stream : kCharacterBodyDynamicsField<Fluid>.read( getTarget() ) )
            {
                count += stream._bEffectOn == SW_TRUE ? 1.0f : 0.0f;
            }
            return count;
        }
    };
} // namespace sw

#include "CharacterBodyDynamicsDevEntries.cpp.gen.inl"
