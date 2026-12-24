#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Needs/NeedSet.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Gameplay/Needs/NeedCatalog.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    void NeedSet::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }

    void NeedEnvironment::set( const hashed_string& name, float32 value )
    {
        for ( NeedInput& input : _listInput )
        {
            if ( input._name == name )
            {
                input._value = value;
                return;
            }
        }
        NeedInput input{};
        input._name  = name;
        input._value = value;
        _listInput.push_back( input );
    }

    float32 NeedEnvironment::get( const hashed_string& name ) const
    {
        for ( const NeedInput& input : _listInput )
        {
            if ( input._name == name )
                return input._value;
        }
        return 0.0f;
    }

    void NeedSet::reset( const NeedCatalog& catalog )
    {
        _listValue.clear();
        for ( const NeedDef& def : catalog.getNeeds() )
        {
            NeedValue value{};
            value._id        = def._id;
            value._value     = def._max * def._startRatio;
            value._sinceLoss = def._recoveryDelayUnits;
            _listValue.push_back( value );
        }
    }

    bool NeedSet::isMatching( const NeedCatalog& catalog ) const
    {
        const vector<NeedDef>& listDef = catalog.getNeeds();
        if ( _listValue.size() != listDef.size() )
            return false;
        for ( size_t index = 0; index < listDef.size(); ++index )
        {
            const NeedValue& value        = _listValue[index];
            const NeedDef&   def          = listDef[index];
            const bool       bWithinMax   = value._value <= def._max + value._maxBonus && value._buffer <= def._bufferMax;
            const bool       bLockAllowed = value._bExhausted == SW_FALSE || def._exhaustRecover > 0.0f;
            const bool       bFits        = value._id == def._id && bWithinMax && bLockAllowed;
            if ( bFits == false )
                return false;
        }
        return true;
    }

    const NeedValue* NeedSet::find( const hashed_string& needID ) const
    {
        for ( const NeedValue& value : _listValue )
        {
            if ( value._id == needID )
                return &value;
        }
        return nullptr;
    }

    NeedValue* NeedSet::findMutable( const hashed_string& needID )
    {
        return const_cast<NeedValue*>( find( needID ) );
    }

    void NeedSet::advance( const NeedCatalog& catalog, float32 elapsed, const NeedEnvironment& environment )
    {
        if ( elapsed <= 0.0f )
            return;
        // 다른 수치를 바꾸는 단계 속도는 걸음을 시작할 때의 값으로 모은다 — 적은 순서에 결과가 달라지지 않게.
        for ( NeedValue& value : _listValue )
        {
            value._drift = 0.0f;
        }
        for ( const NeedValue& value : _listValue )
        {
            const NeedStageDef* pStage = findStage( catalog, value._id );
            if ( pStage == nullptr )
                continue;
            for ( const NeedDriftDef& drift : pStage->_listDrift )
            {
                NeedValue* pTarget = findMutable( drift._need );
                if ( pTarget != nullptr )
                    pTarget->_drift += drift._rate;
            }
        }
        for ( NeedValue& value : _listValue )
        {
            const NeedDef* pDef = catalog.findNeed( value._id );
            if ( pDef == nullptr )
                continue;
            const float32 max        = pDef->_max + value._maxBonus;
            const bool    bUntouched = pDef->_bProgressOnceHurt && value._value >= max;
            const float32 baseRate   = ( bUntouched ? 0.0f : pDef->_rate ) + value._drift;
            float32       loss       = baseRate < 0.0f ? -baseRate : 0.0f;
            for ( const NeedStressDef& stress : pDef->_listStress )
            {
                float32 input = environment.get( stress._input );
                if ( stress._reducedBy.empty() == false )
                    input = MathUtil::max( 0.0f, input - environment.get( stress._reducedBy ) );
                loss += stress._rate * input;
            }
            loss *= elapsed;
            if ( loss > 0.0f )
            {
                const float32 buffered = MathUtil::min( value._buffer, loss );
                value._buffer -= buffered;
                value._value     = MathUtil::max( 0.0f, value._value - ( loss - buffered ) );
                value._sinceLoss = 0.0f;
                updateExhaustedLock( *pDef, value );
                continue;
            }
            value._sinceLoss += elapsed;
            float32 gain = -loss;
            if ( baseRate > 0.0f )
                gain += baseRate * MathUtil::clamp( value._sinceLoss - pDef->_recoveryDelayUnits, 0.0f, elapsed ); // 지연이 끝난 뒤의 몫만 찬다
            value._value = MathUtil::min( max, value._value + gain );
            updateExhaustedLock( *pDef, value );
        }
    }

    float32 NeedSet::change( const NeedCatalog& catalog, const hashed_string& needID, float32 amount )
    {
        NeedValue*     pValue = findMutable( needID );
        const NeedDef* pDef   = catalog.findNeed( needID );
        if ( pValue == nullptr || pDef == nullptr )
            return 0.0f;
        const float32 before = pValue->_value;
        if ( amount < 0.0f )
        {
            const float32 buffered = MathUtil::min( pValue->_buffer, -amount );
            pValue->_buffer -= buffered;
            pValue->_value     = MathUtil::max( 0.0f, pValue->_value + amount + buffered );
            pValue->_sinceLoss = 0.0f;
        }
        else
        {
            pValue->_value = MathUtil::min( pDef->_max + pValue->_maxBonus, pValue->_value + amount );
        }
        updateExhaustedLock( *pDef, *pValue );
        return pValue->_value - before;
    }

    bool NeedSet::applyAction( const NeedCatalog& catalog, const hashed_string& actionID, float32 scale, float32 age )
    {
        const NeedActionDef* pAction = catalog.findAction( actionID );
        if ( pAction == nullptr )
            return false;
        const bool bSpoiled = pAction->_spoilAfter > 0.0f && age > pAction->_spoilAfter && pAction->_spoiled.empty() == false;
        if ( bSpoiled )
            pAction = catalog.findAction( pAction->_spoiled ); // 표를 읽을 때 있는 것을 확인했다
        if ( pAction == nullptr )
            return false;
        for ( const NeedChangeDef& entry : pAction->_listChange )
        {
            (void)change( catalog, entry._need, entry._amount * scale );
            NeedValue*     pValue = findMutable( entry._need );
            const NeedDef* pDef   = catalog.findNeed( entry._need );
            if ( pValue != nullptr && pDef != nullptr )
                pValue->_buffer = MathUtil::min( pDef->_bufferMax, pValue->_buffer + entry._buffer * scale );
        }
        return true;
    }

    void NeedSet::setValue( const NeedCatalog& catalog, const hashed_string& needID, float32 value )
    {
        NeedValue*     pValue = findMutable( needID );
        const NeedDef* pDef   = catalog.findNeed( needID );
        if ( pValue == nullptr || pDef == nullptr )
            return;
        pValue->_value = MathUtil::clamp( value, 0.0f, pDef->_max + pValue->_maxBonus );
        updateExhaustedLock( *pDef, *pValue );
    }

    void NeedSet::setMaxBonus( const NeedCatalog& catalog, const hashed_string& needID, float32 bonus )
    {
        NeedValue*     pValue = findMutable( needID );
        const NeedDef* pDef   = catalog.findNeed( needID );
        if ( pValue == nullptr || pDef == nullptr )
            return;
        const float32 newBonus = MathUtil::max( 0.0f, bonus );
        const float32 grown    = MathUtil::max( 0.0f, newBonus - pValue->_maxBonus );
        pValue->_maxBonus      = newBonus;
        pValue->_value         = MathUtil::min( pDef->_max + newBonus, pValue->_value + grown );
        updateExhaustedLock( *pDef, *pValue );
    }

    void NeedSet::refill( const NeedCatalog& catalog, const hashed_string& needID )
    {
        NeedValue*     pValue = findMutable( needID );
        const NeedDef* pDef   = catalog.findNeed( needID );
        if ( pValue == nullptr || pDef == nullptr )
            return;
        pValue->_value      = pDef->_max + pValue->_maxBonus;
        pValue->_sinceLoss  = pDef->_recoveryDelayUnits;
        pValue->_bExhausted = SW_FALSE;
    }

    float32 NeedSet::getMax( const NeedCatalog& catalog, const hashed_string& needID ) const
    {
        const NeedValue* pValue = find( needID );
        const NeedDef*   pDef   = catalog.findNeed( needID );
        return pValue != nullptr && pDef != nullptr ? pDef->_max + pValue->_maxBonus : 0.0f;
    }

    bool NeedSet::isExhausted( const hashed_string& needID ) const
    {
        const NeedValue* pValue = find( needID );
        return pValue != nullptr && pValue->_bExhausted == SW_TRUE;
    }

    void NeedSet::updateExhaustedLock( const NeedDef& def, NeedValue& value )
    {
        if ( def._exhaustRecover <= 0.0f )
            return;
        if ( value._value <= 0.0f )
            value._bExhausted = SW_TRUE;
        else if ( value._value >= def._exhaustRecover )
            value._bExhausted = SW_FALSE;
    }

    float32 NeedSet::getValue( const hashed_string& needID ) const
    {
        const NeedValue* pValue = find( needID );
        return pValue != nullptr ? pValue->_value : 0.0f;
    }

    float32 NeedSet::getRatio( const NeedCatalog& catalog, const hashed_string& needID ) const
    {
        const float32 max = getMax( catalog, needID );
        return max > 0.0f ? getValue( needID ) / max : 0.0f;
    }

    float32 NeedSet::getLowestRatio( const NeedCatalog& catalog ) const
    {
        float32 lowest = 1.0f;
        for ( const NeedValue& value : _listValue )
        {
            lowest = MathUtil::min( lowest, getRatio( catalog, value._id ) );
        }
        return lowest;
    }

    const NeedStageDef* NeedSet::findStage( const NeedCatalog& catalog, const hashed_string& needID ) const
    {
        const NeedDef* pDef = catalog.findNeed( needID );
        if ( pDef == nullptr || find( needID ) == nullptr )
            return nullptr;
        const float32 ratio = getRatio( catalog, needID );
        for ( const NeedStageDef& stage : pDef->_listStage )
        {
            if ( stage._from <= ratio && ratio <= stage._to )
                return &stage;
        }
        return nullptr;
    }

    float32 NeedSet::computeModifier( const NeedCatalog& catalog, const hashed_string& name ) const
    {
        float32 result = 1.0f;
        for ( const NeedValue& value : _listValue )
        {
            const NeedStageDef* pStage = findStage( catalog, value._id );
            if ( pStage == nullptr )
                continue;
            for ( const NeedModifierDef& modifier : pStage->_listModifier )
            {
                if ( modifier._name == name )
                    result *= modifier._value;
            }
        }
        return result;
    }

    const NeedActionDef* NeedSet::findBestAction( const NeedCatalog& catalog ) const
    {
        const NeedActionDef* pBest     = nullptr;
        float32              bestScore = 0.0f;
        for ( const NeedActionDef& action : catalog.getActions() )
        {
            bool bSpoiledOnly = false;
            for ( const NeedActionDef& other : catalog.getActions() )
            {
                bSpoiledOnly = bSpoiledOnly || other._spoiled == action._id;
            }
            if ( bSpoiledOnly )
                continue;
            float32 score = 0.0f;
            for ( const NeedChangeDef& entry : action._listChange )
            {
                const float32 max = getMax( catalog, entry._need );
                if ( max <= 0.0f )
                    continue;
                const float32 missing = max - getValue( entry._need );
                const float32 applied = MathUtil::min( entry._amount, missing );
                score += applied / max * ( 1.0f - getRatio( catalog, entry._need ) );
            }
            if ( score > bestScore )
            {
                bestScore = score;
                pBest     = &action;
            }
        }
        return pBest;
    }
} // namespace sw
