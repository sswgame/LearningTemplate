#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LifeSkillComponent.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LevelProgress.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        const StatefulComponentAutoRegister<LifeSkillComponent> s_lifeSkillStateRegistration{ "LifeSkillComponent" };
    } // namespace

    LifeSkillComponent::LifeSkillComponent( GameObject& owner )
        : Component{ owner }
        , _restore{}
    {
        (void)_restore.open( *this ); // 카탈로그가 없어 늘 열려 있다
    }

    LifeSkillComponent::~LifeSkillComponent() = default;

    void LifeSkillComponent::serializeState( StateIO& io )
    {
        if ( _restore.writeBeforeOpen( io ) )
            return;
        io.reflected( *this );
        io.end();
    }

    int32 LifeSkillComponent::gain( LifeSkillType type, int64 xp )
    {
        if ( xp <= 0 )
            return 0;
        const int32  before = getLevel( type );
        const size_t index  = static_cast<size_t>( type );
        if ( _listXP.size() < kEnumCount<LifeSkillType> )
            _listXP.resize( kEnumCount<LifeSkillType>, 0 );
        _listXP[index] = MathUtil::addSaturated( _listXP[index], xp );
        return getLevel( type ) - before;
    }

    int64 LifeSkillComponent::getTotalXP( LifeSkillType type ) const
    {
        const size_t index = static_cast<size_t>( type );
        return index < _listXP.size() ? _listXP[index] : 0;
    }

    int32 LifeSkillComponent::getLevel( LifeSkillType type ) const
    {
        ExperienceCurve curve;
        return rebuildCurve( curve ) ? curve.computeLevel( getTotalXP( type ) ) : 1;
    }

    int32 LifeSkillComponent::getYieldBonus( LifeSkillType type ) const
    {
        return ( getLevel( type ) - 1 ) / MathUtil::max( 1, _levelsPerBonus );
    }

    bool LifeSkillComponent::trySpendEnergy( int32 cost )
    {
        if ( cost < 0 || cost > getEnergy() )
            return false;
        _spentEnergy += cost;
        return true;
    }

    void LifeSkillComponent::recoverEnergy( int32 hours )
    {
        const int64 gained = static_cast<int64>( MathUtil::max( hours, 0 ) ) * _energyPerHour;
        _spentEnergy       = static_cast<int32>( MathUtil::max<int64>( 0, _spentEnergy - gained ) );
    }

    int32 LifeSkillComponent::getEnergy() const
    {
        return MathUtil::max( 0, _maxEnergy - _spentEnergy );
    }

    optional<int32> LifeSkillComponent::findLevel( const hashed_string& skill ) const
    {
        const optional<LifeSkillType> type = EnumNameCache::tryParseEnum<LifeSkillType>( skill.c_str() );
        if ( type.has_value() == false )
            return nullopt;
        return getLevel( *type );
    }

    bool LifeSkillComponent::rebuildCurve( ExperienceCurve& outCurve ) const
    {
        ExperienceCurveParams params{};
        params._base     = _baseXP;
        params._exponent = _exponentXP;
        params._maxLevel = _maxLevel;
        return outCurve.setFormula( params );
    }
} // namespace sw
