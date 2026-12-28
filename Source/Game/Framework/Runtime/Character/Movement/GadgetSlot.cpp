#include "pch.h"

#include "Game/Framework/Runtime/Character/Movement/GadgetSlot.h"

#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"

namespace sw
{
    GadgetSlot::GadgetSlot()
        : _armCooldown{}
        , _fuel{ 0.0f }
        , _type{ GadgetType::None }
    {
    }

    void GadgetSlot::equip( GadgetType type, const GadgetRules& rules )
    {
        _type = type;
        _fuel = type == GadgetType::Jet ? static_cast<float32>( rules._jetFuel.toSeconds() ) : 0.0f;
        _armCooldown.clear();
    }

    float32 GadgetSlot::updateJet( const GadgetRules& rules, GameSeconds deltaTime, bool bHeld, bool bGrounded )
    {
        (void)_armCooldown.update( deltaTime );
        if ( _type != GadgetType::Jet )
            return 0.0f;
        if ( bHeld && _fuel > 0.0f )
        {
            DepletionUtil::take( _fuel, deltaTime.count() );
            return rules._jetLiftSpeed;
        }
        if ( bGrounded && bHeld == false )
            _fuel = static_cast<float32>( rules._jetFuel.toSeconds() );
        return 0.0f;
    }

    bool GadgetSlot::punch( const GadgetRules& rules, float32 distance )
    {
        const bool bReady = _type == GadgetType::ExtendArm && _armCooldown.isActive() == false;
        if ( bReady == false || distance > rules._armReach )
            return false;
        _armCooldown.start( rules._armCooldown );
        return true;
    }
} // namespace sw
