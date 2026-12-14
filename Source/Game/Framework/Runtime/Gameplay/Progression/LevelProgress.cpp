#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/LevelProgress.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        struct LevelProgressInternal
        {
            /** @brief 공식 `base × L^exponent + linear × L` 입니다(반올림 전). */
            static float32 computeFormulaXP( float32 base, float32 exponent, float32 linear, int32 level )
            {
                return base * MathUtil::pow( static_cast<float32>( level ), exponent ) + linear * static_cast<float32>( level );
            }
        };
    } // namespace

    ExperienceCurve::ExperienceCurve()
        : _listXPToNext{}
        , _base{ 100.0f }
        , _exponent{ 1.5f }
        , _linear{ 0.0f }
        , _maxLevel{ 99 }
    {
    }

    bool ExperienceCurve::setFormula( float32 base, float32 exponent, float32 linear, int32 maxLevel )
    {
        if ( base < 0.0f || maxLevel < 1 )
        {
            SW_LOG_ERROR_ID( "LevelProgress.ExperienceCurveRefusedFormulaBase", "ExperienceCurve: refused formula base %# maxLevel %# - base must not be negative and maxLevel must be at least 1", base, maxLevel );
            return false;
        }
        // 레벨마다 이 값 이하면 누적(`computeTotalXP` · `computeLevel`)도 int64 에 든다. 무한 · NaN 은 int64 로 바꿀 수 없다.
        const float64 levelLimit = static_cast<float64>( MathUtil::kMaxInt64 / maxLevel );
        for ( int32 level = 1; level < maxLevel; ++level )
        {
            const float64 value = static_cast<float64>( LevelProgressInternal::computeFormulaXP( base, exponent, linear, level ) );
            if ( MathUtil::isFinite( value ) && value <= levelLimit )
                continue;
            SW_LOG_ERROR_ID( "LevelProgress.ExperienceCurveFormulaOverflow", "ExperienceCurve: 레벨 %# 의 필요 경험치 %# 가 유한하지 않거나 레벨 %# 까지의 누적이 int64 를 넘는다 - base · exponent · linear · maxLevel 을 줄인다", level, value, maxLevel );
            return false;
        }
        _listXPToNext.clear();
        _base     = base;
        _exponent = exponent;
        _linear   = linear;
        _maxLevel = maxLevel;
        return true;
    }

    void ExperienceCurve::setTable( const vector<int64>& listXPToNext )
    {
        _listXPToNext = listXPToNext;
        _maxLevel     = static_cast<int32>( listXPToNext.size() ) + 1;
    }

    bool ExperienceCurve::loadFromDetachedText( string_view xmlText, string_view sourceName )
    {
        XMLDocument       doc;
        XMLNode           root;
        ValidationContext context( sourceName );
        const bool        bLoaded = XMLReadUtil::parseRootOrWarn( doc, xmlText, context, "ExperienceCurve", root ) && load( root, context );
        (void)context.report();
        return bLoaded;
    }

    bool ExperienceCurve::load( const XMLNode& node, ValidationContext& context )
    {
        // 표(`<Level xp>`)가 있으면 표, 없으면 공식이다. 표의 xp 는 필수이고 1 이상, 공식의 빠진 칸은 생성자의 초기값이다.
        // 깨진 값 · 범위 밖 값은 오류이고 곡선을 바꾸지 않는다(자르지 않는다).
        bool          bValid = true;
        vector<int64> listXPToNext;
        for ( XMLNode child = node.findChild( "Level" ); child; child = child.findNextSibling( "Level" ) )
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
        ExperienceCurveParams params{ _base, _exponent, _linear, _maxLevel };
        return XMLFields::overlayProperties( node, params, context ) && setFormula( params._base, params._exponent, params._linear, params._maxLevel );
    }

    int64 ExperienceCurve::getXPToNext( int32 level ) const
    {
        if ( level < 1 || level >= _maxLevel )
            return 0;
        if ( _listXPToNext.empty() == false )
            return _listXPToNext[static_cast<size_t>( level - 1 )];
        const float32 value = LevelProgressInternal::computeFormulaXP( _base, _exponent, _linear, level ); // `setFormula` 가 유한 · 범위를 보았다
        return MathUtil::max<int64>( 1, MathUtil::roundToInt<int64>( value ) );
    }

    int64 ExperienceCurve::computeTotalXP( int32 level ) const
    {
        int64 total = 0;
        for ( int32 current = 1; current < MathUtil::min( level, _maxLevel ); ++current )
        {
            total += getXPToNext( current );
        }
        return total;
    }

    int32 ExperienceCurve::computeLevel( int64 totalXP ) const
    {
        int32 level  = 1;
        int64 needed = 0;
        while ( level < _maxLevel )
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
        while ( _level < curve.getMaxLevel() && _xp >= curve.getXPToNext( _level ) )
        {
            _xp -= curve.getXPToNext( _level );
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
        io.check( _xp <= _totalXP ); // 칸 사이 검사만 손으로 — 칸마다의 범위는 `PROPERTY( Min )` 이 지킨다
    }

} // namespace sw
