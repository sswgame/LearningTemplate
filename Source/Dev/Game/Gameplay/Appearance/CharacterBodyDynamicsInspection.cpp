#include "pch.h"

#include "Dev/Game/Gameplay/Appearance/CharacterBodyDynamicsInspection.h"

#include "Engine/Animation/Rig/RigInstance.h"
#include "Engine/Animation/Rig/RigJiggleNode.h"
#include "Engine/Animation/Rig/RigNode.h"
#include "Engine/Animation/Rig/RigSpringChain.h"
#include "Engine/World/Character/Fit/CharacterSurfaceState.h"
#include "Engine/World/Character/PoseModifier/PoseModifierComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/CharacterBodyProfileCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterAppearanceComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterBodyDynamicsComponent.h"

namespace sw
{
    float32 CharacterBodyDynamicsInspection::computeJiggleDisplacement( const CharacterBodyDynamicsComponent& dynamics )
    {
        const PoseModifierComponent* pModifier = dynamics.getOwner().getComponent<PoseModifierComponent>();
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
            const vector<float3>& listParticle = chain.getParticles();
            const vector<float3>& listAnimated = chain.getAnimatedPositions();
            if ( listParticle.empty() || listParticle.size() != listAnimated.size() )
                continue;
            largest = MathUtil::max( largest, ( listParticle.back() - listAnimated.back() ).getLength() );
        }
        return largest;
    }

    float32 CharacterBodyDynamicsInspection::computeFluidWetness( const CharacterBodyDynamicsComponent& dynamics )
    {
        const CharacterAppearanceComponent* pAppearance = dynamics.getOwner().getComponent<CharacterAppearanceComponent>();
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
                for ( const float32 texel : pMask->getTexels() )
                {
                    largest = MathUtil::max( largest, texel );
                }
            }
        }
        return largest;
    }

    float32 CharacterBodyDynamicsInspection::computeMaxSmearDilution( const CharacterBodyDynamicsComponent& dynamics )
    {
        float32 largest = 0.0f;
        for ( const SkinLayerSmearState& smear : dynamics.getSmearStates() )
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
} // namespace sw
