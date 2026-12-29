#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureElementGrid.h"

#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    optional<AdventureMaterial> AdventureElementGrid::RuleIndices::findMaterial( int32 material ) const
    {
        AdventureMaterial found{ AdventureMaterial::Empty };
        const auto        isSame = [this, material]( AdventureMaterial key )
        { return _arrMaterial[key] == material; };
        return EnumRange<AdventureMaterial>::tryGetEnumIf( isSame, found ) ? optional<AdventureMaterial>{ found } : nullopt;
    }

    AdventureElementGrid::AdventureElementGrid( shared_ptr<const ElementRuleCatalog> pTable, const RuleIndices& indices, ElementGrid&& grid )
        : _pTable{ std::move( pTable ) }
        , _indices{ indices }
        , _grid{ std::move( grid ) }
        , _listGridEvent{}
        , _eventBuffer{}
        , _revision{ IdentityToken::make() }
    {
    }

    optional<AdventureElementGrid::RuleIndices> AdventureElementGrid::findRuleIndices( const ElementRuleCatalog& table )
    {
        bool       bAllFound = true;
        const auto require   = [&bAllFound]( const optional<int32>& found, const utf8* pElement, const utf8* pName ) -> int32
        {
            if ( found.has_value() )
                return *found;
            SW_LOG_ERROR_ID( "AdventureElementGrid.TableMissesName", "원소 규칙 테이블에 <%# id=\"%#\"> 가 없다 - 화학 격자를 만들지 않는다", pElement, pName );
            bAllFound = false;
            return constant::InvalidIndex::kInt32;
        };
        RuleIndices indices;
        for ( const AdventureMaterial material : EnumRange<AdventureMaterial>{} )
        {
            const utf8* const pName        = EnumNameCache::getEnumName( material );
            indices._arrMaterial[material] = require( table.findMaterial( hashed_string( pName ) ), "Material", pName );
        }
        indices._burningStatus    = require( table.findStatus( ElementRuleCatalog::kBurningStatus ), "Status", ElementRuleCatalog::kBurningStatus );
        indices._chargedStatus    = require( table.findStatus( ElementRuleCatalog::kChargedStatus ), "Status", ElementRuleCatalog::kChargedStatus );
        indices._updraftFlag      = require( table.findFlag( "Updraft" ), "Flag", "Updraft" );
        indices._fireStimulus     = require( table.findStimulus( "Fire" ), "Stimulus", "Fire" );
        indices._iceStimulus      = require( table.findStimulus( "Ice" ), "Stimulus", "Ice" );
        indices._electricStimulus = require( table.findStimulus( "Electric" ), "Stimulus", "Electric" );
        return bAllFound ? optional<RuleIndices>{ indices } : nullopt;
    }

    bool AdventureElementGrid::hasOnlyKnownMaterials( const ElementRuleCatalog& table, const RuleIndices& indices )
    {
        if ( indices._arrMaterial[AdventureMaterial::Empty] != 0 )
        {
            SW_LOG_ERROR_ID( "AdventureElementGrid.EmptyIsNotFirst", "원소 규칙 테이블의 첫 <Material> 이 Empty 가 아니다 - 기반 격자는 빈 칸을 첫 재질로 둔다" );
            return false;
        }
        const auto isKnown = [&table, &indices]( const optional<int32>& material )
        {
            if ( material.has_value() == false || indices.findMaterial( *material ).has_value() )
                return true;
            SW_LOG_ERROR_ID( "AdventureElementGrid.UnknownMaterial", "원소 규칙이 칸을 '%#' 로 바꾸는데 AdventureMaterial 에 없는 재질이다", table.getMaterials()[static_cast<size_t>( *material )]._id.c_str() );
            return false;
        };
        bool bAllKnown = true;
        for ( const ElementRuleCatalog::StimulusDef& stimulus : table.getStimuli() )
        {
            for ( const ElementStimulusRule& rule : stimulus._listRule )
            {
                bAllKnown = isKnown( rule._setMaterial ) && bAllKnown;
            }
        }
        for ( const ElementStepRule& rule : table.getStepRules() )
        {
            bAllKnown = isKnown( rule._setMaterial ) && bAllKnown;
        }
        return bAllKnown;
    }

    optional<AdventureElementGrid> AdventureElementGrid::make( int32 width, int32 height, shared_ptr<const ElementRuleCatalog> pTable )
    {
        if ( width < 1 || height < 1 )
        {
            SW_LOG_ERROR_ID( "AdventureElementGrid.AdventureElementGridRefusedSizeX", "AdventureElementGrid: refused size %#x%# (both need 1 or more)", width, height );
            return nullopt;
        }
        if ( pTable == nullptr )
        {
            SW_LOG_ERROR_ID( "AdventureElementGrid.NoTable", "원소 규칙 테이블이 없다 - 화학 격자를 만들지 않는다" );
            return nullopt;
        }
        const optional<RuleIndices> indices = findRuleIndices( *pTable );
        if ( indices.has_value() == false || hasOnlyKnownMaterials( *pTable, *indices ) == false )
            return nullopt; // 까닭은 두 검사가 남겼다
        optional<ElementGrid> grid = ElementGrid::make( width, height, *pTable );
        if ( grid.has_value() == false )
            return nullopt;
        return AdventureElementGrid{ std::move( pTable ), *indices, std::move( *grid ) };
    }

    void AdventureElementGrid::setMaterial( const int2& cell, AdventureMaterial material )
    {
        _grid.setMaterial( cell, _indices._arrMaterial[material] );
        _revision = IdentityToken::make();
    }

    AdventureMaterial AdventureElementGrid::getMaterial( const int2& cell ) const
    {
        return _indices.findMaterial( _grid.getMaterial( cell ) ).value(); // `make` 와 읽기가 다른 재질을 들이지 않는다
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
        return applyStimulus( cell, _indices._fireStimulus ) > 0;
    }

    bool AdventureElementGrid::applyIce( const int2& cell )
    {
        return applyStimulus( cell, _indices._iceStimulus ) > 0;
    }

    int32 AdventureElementGrid::applyElectric( const int2& cell )
    {
        return applyStimulus( cell, _indices._electricStimulus );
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
            const optional<AdventureElementEventType> type = EnumNameCache::tryParseEnum<AdventureElementEventType>( string_view( gridEvent._name.c_str() ) );
            if ( type.has_value() == false )
                continue; // 이 격자가 낸 알림이 아니다
            AdventureElementEvent event;
            event._cell = gridEvent._cell;
            event._type = *type;
            _eventBuffer.push( event );
        }
        _eventBuffer.takeAll( outListEvent );
    }

    bool AdventureElementGrid::isBurning( const int2& cell ) const
    {
        return _grid.hasStatus( cell, _indices._burningStatus );
    }

    bool AdventureElementGrid::isCharged( const int2& cell ) const
    {
        return _grid.hasStatus( cell, _indices._chargedStatus );
    }

    bool AdventureElementGrid::hasUpdraft( const int2& cell ) const
    {
        return isBurning( cell ) && _grid.hasFlag( cell, _indices._updraftFlag );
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
        return _grid.countStatus( _indices._burningStatus );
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
            for ( int32 y = 0; y < _grid.getHeight(); ++y )
            {
                for ( int32 x = 0; x < _grid.getWidth(); ++x )
                {
                    if ( _indices.findMaterial( _grid.getMaterial( int2{ x, y } ) ).has_value() == false )
                        io.fail(); // 표에는 있지만 이 키트가 놓지 않는 재질 — 깨진 바이트다
                }
            }
            _revision = IdentityToken::make();
            _listGridEvent.clear();
            _eventBuffer.clear();
        }
    }

} // namespace sw
