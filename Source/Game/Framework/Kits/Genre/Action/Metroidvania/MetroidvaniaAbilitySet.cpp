#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaAbilitySet.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/Metroidvania/MetroidvaniaCatalog.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        struct MetroidvaniaAbilitySetInternal
        {
            // 능력이 고칠 수 있는 칸만 적은 허용 목록이다. 반사 칸 전체(`_halfExtents` · `_slopeInertia`)를 열지 않으려고 손 표로 둔다.
            template <typename TValue>
            struct Field
            {
                const utf8* _pName;
                TValue PlatformerSettings::* _pMember;
            };

            using FloatField    = Field<float32>;
            using DurationField = Field<Duration>;
            using IntField      = Field<int32>;

            template <typename TValue, size_t kCount>
            static const Field<TValue>* findField( const Field<TValue> ( &arrField )[kCount], const hashed_string& name )
            {
                for ( const Field<TValue>& field : arrField )
                {
                    if ( name == hashed_string( field._pName ) )
                        return &field;
                }
                return nullptr;
            }

            static constexpr FloatField kArrFloatField[] = {
                {          "runSpeed",           &PlatformerSettings::_runSpeed},
                {"groundAcceleration", &PlatformerSettings::_groundAcceleration},
                {   "airAcceleration",    &PlatformerSettings::_airAcceleration},
                {        "jumpHeight",         &PlatformerSettings::_jumpHeight},
                {      "maxFallSpeed",       &PlatformerSettings::_maxFallSpeed},
                {    "wallSlideSpeed",     &PlatformerSettings::_wallSlideSpeed},
                {    "wallJumpSpeedX",     &PlatformerSettings::_wallJumpSpeedX},
                {    "wallJumpSpeedY",     &PlatformerSettings::_wallJumpSpeedY},
                {         "dashSpeed",          &PlatformerSettings::_dashSpeed},
                {        "climbSpeed",         &PlatformerSettings::_climbSpeed},
            };

            static constexpr DurationField kArrDurationField[] = {
                {"dashDuration", &PlatformerSettings::_dashDuration},
                {"dashCooldown", &PlatformerSettings::_dashCooldown},
            };

            static constexpr IntField kArrIntField[] = {
                {"extraJumpCount", &PlatformerSettings::_extraJumpCount},
                {  "airDashCount",   &PlatformerSettings::_airDashCount},
            };

            static constexpr const utf8* kWallJumpName = "wallJump";
            static constexpr const utf8* kDashName     = "dash";
        };
    } // namespace
} // namespace sw

namespace sw
{
    MetroidvaniaAbilitySet::MetroidvaniaAbilitySet()
        : _pCatalog{ nullptr }
        , _baseSettings{}
    {
    }

    void MetroidvaniaAbilitySet::initialize( const MetroidvaniaCatalog& catalog )
    {
        _pCatalog                     = &catalog;
        _baseSettings                 = catalog.getBaseMotor();
        _baseSettings._bWallJump      = SW_FALSE;
        _baseSettings._extraJumpCount = 0;
        _baseSettings._airDashCount   = 0;
        _listAbility.clear();
    }

    bool MetroidvaniaAbilitySet::grantAbility( const hashed_string& abilityID, GameFlags& flags )
    {
        if ( _pCatalog == nullptr || hasAbility( abilityID ) )
            return false;
        const MetroidvaniaAbilityDef* pAbility = _pCatalog->findAbility( abilityID );
        if ( pAbility == nullptr )
            return false;
        _listAbility.push_back( pAbility->_id );
        flags.setFlag( pAbility->_flag, 1 );
        return true;
    }

    int32 MetroidvaniaAbilitySet::restoreFromFlags( const GameFlags& flags )
    {
        _listAbility.clear();
        if ( _pCatalog == nullptr )
            return 0;
        for ( const MetroidvaniaAbilityDef& ability : _pCatalog->getAbilities() )
        {
            if ( flags.hasFlag( ability._flag ) )
                _listAbility.push_back( ability._id );
        }
        return static_cast<int32>( _listAbility.size() );
    }

    bool MetroidvaniaAbilitySet::hasAbility( const hashed_string& abilityID ) const
    {
        return VectorUtil::contains( _listAbility, abilityID );
    }

    void MetroidvaniaAbilitySet::applyToSettings( PlatformerSettings& outSettings ) const
    {
        outSettings = _baseSettings;
        if ( _pCatalog == nullptr )
            return;
        const hashed_string wallJumpName( MetroidvaniaAbilitySetInternal::kWallJumpName );
        for ( const hashed_string& abilityID : _listAbility )
        {
            const MetroidvaniaAbilityDef* pAbility = _pCatalog->findAbility( abilityID );
            if ( pAbility == nullptr )
                continue;
            for ( const StatValue& value : pAbility->_motor.getValues() )
            {
                if ( value._name == wallJumpName )
                {
                    outSettings._bWallJump = value._value != 0.0f ? SW_TRUE : outSettings._bWallJump;
                    continue;
                }
                const MetroidvaniaAbilitySetInternal::FloatField*    pFloat    = MetroidvaniaAbilitySetInternal::findField( MetroidvaniaAbilitySetInternal::kArrFloatField, value._name );
                const MetroidvaniaAbilitySetInternal::DurationField* pDuration = MetroidvaniaAbilitySetInternal::findField( MetroidvaniaAbilitySetInternal::kArrDurationField, value._name );
                const MetroidvaniaAbilitySetInternal::IntField*      pInt      = MetroidvaniaAbilitySetInternal::findField( MetroidvaniaAbilitySetInternal::kArrIntField, value._name );
                if ( pFloat != nullptr )
                    outSettings.*pFloat->_pMember += value._value;
                if ( pDuration != nullptr )
                    outSettings.*pDuration->_pMember += Duration::fromSeconds( value._value );
                if ( pInt != nullptr )
                    outSettings.*pInt->_pMember += MathUtil::roundToInt<int32>( value._value );
            }
        }
        // 다 더한 뒤에 한 번만 자른다. 더하는 중에 자르면 결과가 얻은 순서에 달려, 플래그로 복원한(카탈로그 순서) 몸이 세이브 전과 달라진다.
        for ( const MetroidvaniaAbilitySetInternal::IntField& field : MetroidvaniaAbilitySetInternal::kArrIntField )
        {
            outSettings.*field._pMember = MathUtil::max( 0, outSettings.*field._pMember );
        }
    }

    void MetroidvaniaAbilitySet::applyToMotor( PlatformerMotor2D& motor ) const
    {
        PlatformerSettings settings;
        applyToSettings( settings );
        motor.setSettings( settings );
    }

    PlatformerInput MetroidvaniaAbilitySet::filterInput( const PlatformerInput& input ) const
    {
        PlatformerInput filtered = input;
        if ( canDash() == false )
            filtered._bDashPressed = SW_FALSE;
        return filtered;
    }

    bool MetroidvaniaAbilitySet::canDash() const
    {
        if ( _pCatalog == nullptr )
            return false;
        const hashed_string dashName( MetroidvaniaAbilitySetInternal::kDashName );
        for ( const hashed_string& abilityID : _listAbility )
        {
            const MetroidvaniaAbilityDef* pAbility = _pCatalog->findAbility( abilityID );
            if ( pAbility != nullptr && pAbility->_motor.getValue( dashName ) != 0.0f )
                return true;
        }
        return false;
    }

    bool MetroidvaniaAbilitySet::isMotorSettingName( const hashed_string& name )
    {
        if ( name == hashed_string( MetroidvaniaAbilitySetInternal::kWallJumpName ) || name == hashed_string( MetroidvaniaAbilitySetInternal::kDashName ) )
            return true;
        return MetroidvaniaAbilitySetInternal::findField( MetroidvaniaAbilitySetInternal::kArrFloatField, name ) != nullptr || MetroidvaniaAbilitySetInternal::findField( MetroidvaniaAbilitySetInternal::kArrDurationField, name ) != nullptr || MetroidvaniaAbilitySetInternal::findField( MetroidvaniaAbilitySetInternal::kArrIntField, name ) != nullptr;
    }

    void MetroidvaniaAbilitySet::serializeState( StateIO& io )
    {
        if ( io.check( _pCatalog != nullptr ) == false )
            return;
        io.reflected( *this );
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 얻은 능력은 카탈로그의 것이고 겹치지 않는다(카탈로그 대조는 리플렉션 밖)
        for ( const hashed_string& abilityID : _listAbility )
        {
            io.check( _pCatalog->findAbility( abilityID ) != nullptr );
        }
        io.check( VectorUtil::findDuplicate( _listAbility ) == nullptr );
    }

} // namespace sw
