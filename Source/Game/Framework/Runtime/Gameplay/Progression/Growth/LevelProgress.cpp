#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/LevelProgress.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /** @brief 경험치 표의 한 줄(`<Level xp>`)입니다. */
    REFLECT()
    struct ExperienceLevelParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 1 )
        int32 _xp{ 1 };
    };

    float32 ExperienceCurveParams::computeXP( int32 level ) const
    {
        return _base * MathUtil::pow( static_cast<float32>( level ), _exponent ) + _linear * static_cast<float32>( level );
    }

    ExperienceCurve::ExperienceCurve()
        : _listXPToNext{}
        , _params{ 100.0f, 1.5f, 0.0f, 99 }
    {
    }

    bool ExperienceCurve::setFormula( const ExperienceCurveParams& params )
    {
        if ( params._base < 0.0f || params._maxLevel < 1 )
        {
            SW_LOG_ERROR_ID( "LevelProgress.ExperienceCurveRefusedFormulaBase", "ExperienceCurve: refused formula base %# maxLevel %# - base must not be negative and maxLevel must be at least 1", params._base,
                             params._maxLevel );
            return false;
        }
        // 레벨마다 이 값 이하면 누적(`computeTotalXP` · `computeLevel`)도 int64 에 든다. 무한 · NaN 은 int64 로 바꿀 수 없다.
        const int64   levelLimitXP = MathUtil::kMaxInt64 / params._maxLevel;
        const float64 levelLimit   = static_cast<float64>( levelLimitXP );
        for ( int32 level = 1; level < params._maxLevel; ++level )
        {
            const float64 value = static_cast<float64>( params.computeXP( level ) );
            if ( MathUtil::isFinite( value ) && value <= levelLimit )
                continue;
            SW_LOG_ERROR_ID( "LevelProgress.ExperienceCurveFormulaOverflow", "ExperienceCurve: 레벨 %# 의 필요 경험치 %# 가 유한하지 않거나 레벨 %# 까지의 누적이 int64 를 넘는다 - base · exponent · linear · maxLevel 을 줄인다", level, value,
                             params._maxLevel );
            return false;
        }
        _listXPToNext.clear();
        _params = params;
        return true;
    }

    void ExperienceCurve::setTable( const vector<int64>& listXPToNext )
    {
        _listXPToNext     = listXPToNext;
        _params._maxLevel = static_cast<int32>( listXPToNext.size() ) + 1;
    }

    bool ExperienceCurve::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        return XMLReadUtil::loadDetachedDocument( xmlText, sourceName, "ExperienceCurve", *this, &ExperienceCurve::load );
    }

    bool ExperienceCurve::load( const XMLNode& node, ValidationContext& context )
    {
        // 표(`<Level xp>`)가 있으면 표, 없으면 공식이다. 표의 xp 는 필수이고 1 이상, 공식의 빠진 칸은 생성자의 초기값이다.
        // 깨진 값 · 범위 밖 값은 오류이고 곡선을 바꾸지 않는다(자르지 않는다).
        bool          bValid = true;
        vector<int64> listXPToNext;
        for ( const XMLNode child : node.children( "Level" ) )
        {
            auto [level, bLevelRead] = XMLFields::readProperties<ExperienceLevelParams>( child, context ); // xp 필수 · >= 1 은 PROPERTY 가 본다
            if ( bLevelRead )
                listXPToNext.push_back( level._xp );
            else
                bValid = false;
        }
        if ( bValid == false )
            return false;
        if ( listXPToNext.empty() == false )
        {
            setTable( listXPToNext );
            return true;
        }
        ExperienceCurveParams params = _params;
        return XMLFields::overlayProperties( node, params, context ) && setFormula( params );
    }

    int64 ExperienceCurve::getXPToNext( int32 level ) const
    {
        if ( level < 1 || level >= _params._maxLevel )
            return 0;
        if ( _listXPToNext.empty() == false )
            return _listXPToNext[static_cast<size_t>( level - 1 )];
        const float32 value = _params.computeXP( level ); // `setFormula` 가 유한 · 범위를 보았다
        return MathUtil::max<int64>( 1, MathUtil::roundToInt<int64>( value ) );
    }

    int64 ExperienceCurve::computeTotalXP( int32 level ) const
    {
        int64 total = 0;
        for ( int32 current = 1; current < MathUtil::min( level, _params._maxLevel ); ++current )
        {
            total += getXPToNext( current );
        }
        return total;
    }

    int32 ExperienceCurve::computeLevel( int64 totalXP ) const
    {
        int32 level  = 1;
        int64 needed = 0;
        while ( level < _params._maxLevel )
        {
            needed += getXPToNext( level );
            if ( totalXP < needed )
                break;
            ++level;
        }
        return level;
    }

    int32 LevelProgress::addXP( const ExperienceCurve& curve, int64 amount )
    {
        if ( amount <= 0 || _level >= curve.getMaxLevel() )
            return 0;
        amount = MathUtil::min( amount, MathUtil::kMaxInt64 - _totalXP ); // 최고 레벨까지의 누적은 int64 에 들어(`setFormula`) 잘린 몫도 최고 레벨에서 버려진다
        _totalXP += amount;
        _xp += amount;
        int32 gained = 0;
        while ( _level < curve.getMaxLevel() )
        {
            const int64 xpToNext = curve.getXPToNext( _level ); // 공식 곡선은 호출마다 pow 를 셈한다 — 한 번만
            if ( _xp < xpToNext )
                break;
            _xp -= xpToNext;
            ++_level;
            ++gained;
        }
        if ( _level >= curve.getMaxLevel() )
        {
            _totalXP -= _xp; // 넘친 것은 버린다
            _xp = 0;
        }
        return gained;
    }

    void LevelProgress::setLevel( const ExperienceCurve& curve, int32 level )
    {
        _level   = MathUtil::clamp( level, 1, curve.getMaxLevel() );
        _xp      = 0;
        _totalXP = curve.computeTotalXP( _level );
    }

    float32 LevelProgress::computeRatio( const ExperienceCurve& curve ) const
    {
        const int64 toNext = curve.getXPToNext( _level );
        return toNext <= 0 ? 1.0f : static_cast<float32>( _xp ) / static_cast<float32>( toNext );
    }

    void LevelProgress::serializeState( StateIO& io )
    {
        io.reflected( *this );
        io.validate( _xp <= _totalXP ); // 칸 사이 검사만 손으로 — 칸마다의 범위는 `PROPERTY( Min )` 이 지킨다
    }

} // namespace sw

#include "LevelProgress.cpp.gen.inl"
