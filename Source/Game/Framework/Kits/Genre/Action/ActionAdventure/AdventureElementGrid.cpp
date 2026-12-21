#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureElementGrid.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct AdventureElementGridInternal
        {
            /** @brief 표의 알림 이름입니다. 열거자 이름과 같다(읽을 때는 `tryParseEnum`). */
            static hashed_string makeEventName( AdventureElementEventKind kind ) { return hashed_string( getEnumName( kind ) ); }

            static ElementStimulusRule makeRule( AdventureElementEventKind kind )
            {
                ElementStimulusRule rule;
                rule._event = makeEventName( kind );
                return rule;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    AdventureElementGrid::AdventureElementGrid( RuleSet&& rules, ElementGrid&& grid )
        : _rules{ std::move( rules ) }
        , _grid{ std::move( grid ) }
        , _listGridEvent{}
        , _eventBuffer{}
        , _revision{ IdentityToken::make() }
    {
        _grid.setTable( _rules._table ); // 격자는 옮기기 전의 표를 가리켰다
    }

    AdventureElementGrid::AdventureElementGrid( const AdventureElementGrid& other )
        : _rules{ other._rules }
        , _grid{ other._grid }
        , _listGridEvent{}
        , _eventBuffer{ other._eventBuffer }
        , _revision{ other._revision }
    {
        _grid.setTable( _rules._table );
    }

    AdventureElementGrid& AdventureElementGrid::operator=( const AdventureElementGrid& other )
    {
        if ( this == &other )
            return *this;
        _rules       = other._rules;
        _grid        = other._grid;
        _eventBuffer = other._eventBuffer;
        _revision    = other._revision;
        _grid.setTable( _rules._table );
        return *this;
    }

    void AdventureElementGrid::RuleSet::populate()
    {
        using Internal = AdventureElementGridInternal;
        _table.clear();
        _table.setStepTime( _settings._stepTime.toSecondsFloat32() );
        // 이 표는 코드가 정한 것이라 더하기는 실패하지 않는다(실패하면 결함 — value 가 단언한다).
        const int32 flammable  = _table.addFlag( "Flammable" ).value();
        const int32 conductive = _table.addFlag( "Conductive" ).value();
        _updraftFlag           = _table.addFlag( "Updraft" ).value();
        _burningStatus         = _table.addStatus( "Burning", ElementStatusKind::Age ).value();
        _chargedStatus         = _table.addStatus( "Charged", ElementStatusKind::Countdown, _settings._chargeSteps ).value();
        // 재질 번호는 `AdventureMaterial` 의 순서와 같다
        const int32 empty = _table.addMaterial( "Empty", {} ).value();
        const int32 grass = _table.addMaterial( "Grass", { hashed_string( "Flammable" ), hashed_string( "Updraft" ) } ).value();
        const int32 wood  = _table.addMaterial( "Wood", { hashed_string( "Flammable" ) } ).value();
        (void)_table.addMaterial( "Metal", { hashed_string( "Conductive" ) } ).value();
        const int32 water = _table.addMaterial( "Water", { hashed_string( "Conductive" ) } ).value();
        const int32 ice   = _table.addMaterial( "Ice", {} ).value();
        _table.setMaterialParam( grass, "burnSteps", _settings._grassBurnSteps );
        _table.setMaterialParam( wood, "burnSteps", _settings._woodBurnSteps );

        _fireStimulus             = _table.addStimulus( "Fire" );
        ElementStimulusRule melt  = Internal::makeRule( AdventureElementEventKind::Melted );
        melt._material            = ice;
        melt._setMaterial         = water;
        ElementStimulusRule light = Internal::makeRule( AdventureElementEventKind::Ignited );
        light._flag               = flammable;
        light._without            = _burningStatus;
        light._addStatus          = _burningStatus;
        _table.addStimulusRule( _fireStimulus, melt );
        _table.addStimulusRule( _fireStimulus, light );

        _iceStimulus                   = _table.addStimulus( "Ice" );
        ElementStimulusRule extinguish = Internal::makeRule( AdventureElementEventKind::Extinguished );
        extinguish._status             = _burningStatus;
        extinguish._removeStatus       = _burningStatus;
        ElementStimulusRule freeze     = Internal::makeRule( AdventureElementEventKind::Frozen );
        freeze._material               = water;
        freeze._setMaterial            = ice;
        freeze._removeStatus           = _chargedStatus;
        _table.addStimulusRule( _iceStimulus, extinguish );
        _table.addStimulusRule( _iceStimulus, freeze );

        // 부도체에 떨어진 번개는 그 칸에만 작용한다. 그 위의 생물은 게임이 처리한다.
        _electricStimulus           = _table.addStimulus( "Electric" );
        ElementStimulusRule conduct = Internal::makeRule( AdventureElementEventKind::Electrified );
        conduct._flag               = conductive;
        conduct._floodStatus        = _chargedStatus;
        conduct._floodThrough       = conductive;
        ElementStimulusRule strike  = Internal::makeRule( AdventureElementEventKind::Electrified );
        strike._addStatus           = _chargedStatus;
        _table.addStimulusRule( _electricStimulus, conduct );
        _table.addStimulusRule( _electricStimulus, strike );

        ElementStepRule burnOut;
        burnOut._kind        = ElementStepRuleKind::Expire;
        burnOut._status      = _burningStatus;
        burnOut._stepsParam  = hashed_string( "burnSteps" );
        burnOut._setMaterial = empty;
        burnOut._event       = Internal::makeEventName( AdventureElementEventKind::BurnedOut );
        ElementStepRule thaw;
        thaw._kind        = ElementStepRuleKind::Convert;
        thaw._status      = _burningStatus;
        thaw._material    = ice;
        thaw._setMaterial = water;
        thaw._event       = Internal::makeEventName( AdventureElementEventKind::Melted );
        ElementStepRule spread;
        spread._kind       = ElementStepRuleKind::Spread;
        spread._status     = _burningStatus;
        spread._toFlag     = flammable;
        spread._after      = _settings._spreadDelaySteps;
        spread._pattern    = ElementSpreadPattern::Wind;
        spread._bCrosswind = _settings._bCrosswindSpread;
        spread._event      = Internal::makeEventName( AdventureElementEventKind::Ignited );
        _table.addStepRule( burnOut );
        _table.addStepRule( thaw );
        _table.addStepRule( spread );
    }

    optional<AdventureElementGrid> AdventureElementGrid::make( int32 width, int32 height, const AdventureElementRules& settings )
    {
        if ( ConfigRangeUtil::acceptRanges( settings, "AdventureElementGrid" ) == false )
            return nullopt;
        if ( width < 1 || height < 1 )
        {
            SW_LOG_ERROR_ID( "AdventureElementGrid.AdventureElementGridRefusedSizeX", "AdventureElementGrid: refused size %#x%# (both need 1 or more)", width, height );
            return nullopt;
        }
        RuleSet rules;
        rules._settings = settings;
        rules.populate();
        optional<ElementGrid> grid = ElementGrid::make( width, height, rules._table );
        if ( grid.has_value() == false )
            return nullopt;
        return AdventureElementGrid{ std::move( rules ), std::move( *grid ) };
    }

    void AdventureElementGrid::setMaterial( const int2& cell, AdventureMaterial material )
    {
        _grid.setMaterial( cell, static_cast<int32>( material ) );
        _revision = IdentityToken::make();
    }

    AdventureMaterial AdventureElementGrid::getMaterial( const int2& cell ) const
    {
        return static_cast<AdventureMaterial>( _grid.getMaterial( cell ) );
    }

    void AdventureElementGrid::setWind( const int2& wind )
    {
        _grid.setWind( wind );
    }

    int32 AdventureElementGrid::applyStimulus( const int2& cell, int32 stimulus )
    {
        const int32 changedCount = _grid.applyStimulus( cell, stimulus );
        if ( changedCount > 0 )
            _revision = IdentityToken::make();
        return changedCount;
    }

    bool AdventureElementGrid::applyFire( const int2& cell )
    {
        return applyStimulus( cell, _rules._fireStimulus ) > 0;
    }

    bool AdventureElementGrid::applyIce( const int2& cell )
    {
        return applyStimulus( cell, _rules._iceStimulus ) > 0;
    }

    int32 AdventureElementGrid::applyElectric( const int2& cell )
    {
        return applyStimulus( cell, _rules._electricStimulus );
    }

    void AdventureElementGrid::step()
    {
        _grid.step();
        _revision = IdentityToken::make();
    }

    int32 AdventureElementGrid::update( GameSeconds frameTime )
    {
        const int32 stepCount = _grid.update( frameTime );
        if ( stepCount > 0 )
            _revision = IdentityToken::make();
        return stepCount;
    }

    void AdventureElementGrid::pollEvents( vector<AdventureElementEvent>& outListEvent )
    {
        _listGridEvent.clear();
        _grid.pollEvents( _listGridEvent );
        for ( const ElementEvent& gridEvent : _listGridEvent )
        {
            const optional<AdventureElementEventKind> kind = tryParseEnum<AdventureElementEventKind>( string_view( gridEvent._name.c_str() ) );
            if ( kind.has_value() == false )
                continue; // 이 격자가 낸 알림이 아니다
            AdventureElementEvent event;
            event._cell = gridEvent._cell;
            event._type = *kind;
            _eventBuffer.push( event );
        }
        _eventBuffer.moveAllTo( outListEvent );
    }

    bool AdventureElementGrid::isBurning( const int2& cell ) const
    {
        return _grid.hasStatus( cell, _rules._burningStatus );
    }

    bool AdventureElementGrid::isCharged( const int2& cell ) const
    {
        return _grid.hasStatus( cell, _rules._chargedStatus );
    }

    bool AdventureElementGrid::hasUpdraft( const int2& cell ) const
    {
        return isBurning( cell ) && _grid.hasFlag( cell, _rules._updraftFlag );
    }

    void AdventureElementGrid::collectUpdraft( vector<int2>& outListCell ) const
    {
        outListCell.clear();
        for ( int32 y = 0; y < _grid.getHeight(); ++y )
        {
            for ( int32 x = 0; x < _grid.getWidth(); ++x )
            {
                if ( hasUpdraft( int2{ x, y } ) )
                    outListCell.push_back( int2{ x, y } );
            }
        }
    }

    int32 AdventureElementGrid::countBurning() const
    {
        return _grid.countStatus( _rules._burningStatus );
    }

    uint64 AdventureElementGrid::computeStateHash() const
    {
        return _grid.computeStateHash();
    }

    void AdventureElementGrid::serializeState( StateIO& io )
    {
        io.value( _grid ); // 격자가 크기 불일치와 깨진 데이터를 스스로 거절한다
        if ( io.isReading() )
        {
            _revision = IdentityToken::make();
            _listGridEvent.clear();
            _eventBuffer.clear();
        }
    }

} // namespace sw
