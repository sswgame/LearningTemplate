#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/Director/AIDirectorIntensityModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Character/AI/Director/AIDirectorProfile.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        struct AIDirectorIntensityInternal
        {
            static float32 clampContribution( const AIDirectorSignalDef& signal, float32 value ) { return signal._max.has_value() ? MathUtil::min( *signal._max, value ) : value; }
        };
    } // namespace
} // namespace sw

namespace sw
{
    AIDirectorIntensityModel::AIDirectorIntensityModel()
        : _pDef{ nullptr }
    {
    }

    void AIDirectorIntensityModel::initialize( const AIDirectorIntensityDef* pDef )
    {
        _pDef = pDef;
        reset();
    }

    void AIDirectorIntensityModel::reset()
    {
        _listSignalValue.assign( _pDef != nullptr ? _pDef->_listSignal.size() : 0, 0.0f );
        _stress = 0.0f;
        _calmElapsed.reset();
    }

    optional<int32> AIDirectorIntensityModel::findSignalIndex( const hashed_string& signalID ) const
    {
        if ( _pDef == nullptr )
            return nullopt;
        return VectorUtil::findIndexBy<&AIDirectorSignalDef::_id, int32>( _pDef->_listSignal, signalID );
    }

    void AIDirectorIntensityModel::recordCombat()
    {
        _calmElapsed = 0.0f;
    }

    bool AIDirectorIntensityModel::addSignal( const hashed_string& signalID, float32 amount )
    {
        const optional<int32> foundSignal = findSignalIndex( signalID );
        if ( foundSignal.has_value() == false || MathUtil::isFinite( amount ) == false ) // NaN 은 clamp 를 지나 스트레스에 눌러앉는다
            return false;
        const int32                signalIndex = *foundSignal;
        const AIDirectorSignalDef& signal      = _pDef->_listSignal[static_cast<size_t>( signalIndex )];
        if ( signal._kind != AIDirectorSignalKind::Impulse )
            return false;
        _listSignalValue[static_cast<size_t>( signalIndex )] = amount;
        const float32 added                                  = AIDirectorIntensityInternal::clampContribution( signal, MathUtil::max( 0.0f, amount ) * signal._scale );
        _stress                                              = MathUtil::clamp( _stress + added, 0.0f, _pDef->_max );
        if ( signal._bCombat )
            recordCombat();
        return true;
    }

    bool AIDirectorIntensityModel::setSignal( const hashed_string& signalID, float32 value )
    {
        const optional<int32> foundSignal = findSignalIndex( signalID );
        if ( foundSignal.has_value() == false || MathUtil::isFinite( value ) == false )
            return false;
        const int32                signalIndex = *foundSignal;
        const AIDirectorSignalDef& signal      = _pDef->_listSignal[static_cast<size_t>( signalIndex )];
        if ( signal._kind == AIDirectorSignalKind::Impulse )
            return false;
        _listSignalValue[static_cast<size_t>( signalIndex )] = value;
        return true;
    }

    void AIDirectorIntensityModel::update( float32 deltaTime )
    {
        const bool bTimeAdvanced = MathUtil::isFinite( deltaTime ) && deltaTime > 0.0f;
        if ( _pDef == nullptr || bTimeAdvanced == false )
            return;
        bool bCombatNow = false;
        for ( size_t index = 0; index < _pDef->_listSignal.size(); ++index )
        {
            const AIDirectorSignalDef& signal = _pDef->_listSignal[index];
            if ( signal._kind != AIDirectorSignalKind::Rate || _listSignalValue[index] <= 0.0f )
                continue;
            const float32 perSecond = AIDirectorIntensityInternal::clampContribution( signal, _listSignalValue[index] * signal._scale );
            _stress += perSecond * deltaTime;
            bCombatNow = bCombatNow || signal._bCombat;
        }
        if ( bCombatNow )
            _calmElapsed = 0.0f;
        else if ( _calmElapsed.has_value() )
            *_calmElapsed += deltaTime;
        const float32 decayDelay = _pDef->_decayDelaySeconds.toSecondsFloat32();
        if ( _calmElapsed.has_value() == false || *_calmElapsed > decayDelay )
        {
            // 식기는 지연이 끝난 순간부터 센다 — 이번 프레임에 지연을 넘었으면 넘은 만큼만 식는다. 싸운 적이 없으면 이번 프레임 내내 식는다.
            const float32 decayTime = _calmElapsed.has_value() ? MathUtil::min( deltaTime, *_calmElapsed - decayDelay ) : deltaTime;
            _stress -= _pDef->_decayPerSecond * decayTime;
        }
        _stress = MathUtil::clamp( _stress, 0.0f, _pDef->_max );
    }

    float32 AIDirectorIntensityModel::computeLevelFloor() const
    {
        float32 floor = 0.0f;
        for ( size_t index = 0; index < _pDef->_listSignal.size(); ++index )
        {
            const AIDirectorSignalDef& signal = _pDef->_listSignal[index];
            if ( signal._kind == AIDirectorSignalKind::Level )
                floor += AIDirectorIntensityInternal::clampContribution( signal, MathUtil::max( 0.0f, _listSignalValue[index] ) * signal._scale );
        }
        return floor;
    }

    float32 AIDirectorIntensityModel::getIntensity() const
    {
        if ( _pDef == nullptr )
            return 0.0f;
        return MathUtil::min( _pDef->_max, MathUtil::max( _stress, computeLevelFloor() ) );
    }

    float32 AIDirectorIntensityModel::getSignal( const hashed_string& signalID ) const
    {
        const optional<int32> signalIndex = findSignalIndex( signalID );
        return signalIndex.has_value() ? _listSignalValue[static_cast<size_t>( *signalIndex )] : 0.0f;
    }

    void AIDirectorIntensityModel::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }

    void AIDirectorIntensityModel::validateRead( ValidationContext& context ) const
    {
        // 신호 수와 스트레스 상한은 정의가 정한다(하한은 칸의 `PROPERTY( Min )`). 평온 시간의 NaN 은 비교가 거짓이라 함께 걸린다.
        const size_t  signalCount = _pDef != nullptr ? _pDef->_listSignal.size() : 0;
        const float32 maxStress   = _pDef != nullptr ? _pDef->_max : 0.0f;
        if ( _listSignalValue.size() != signalCount )
            context.addError( "intensity model signal count does not match its definition" );
        if ( ( _stress <= maxStress ) == false )
            context.addError( "intensity model stress is above its definition max" );
        if ( _calmElapsed.has_value() && ( 0.0f <= *_calmElapsed ) == false )
            context.addError( "intensity model calm time is negative" );
    }

} // namespace sw
