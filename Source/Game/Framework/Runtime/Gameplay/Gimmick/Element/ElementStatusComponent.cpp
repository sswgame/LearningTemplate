#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Gimmick/Element/ElementStatusComponent.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Element/ElementRuleCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Trigger/GimmickTriggerComponent.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        const StatefulComponentRegistrar<ElementStatusComponent> s_elementStatusComponentStateRegistration{ "ElementStatusComponent" };
    } // namespace

    ElementStatusComponent::ElementStatusComponent( GameObject& owner )
        : Component{ owner }
        , _restore{}
        , _pTable{}
        , _tableReload{}
    {
    }

    void ElementStatusComponent::rebuild()
    {
        _tableReload.markSeen();
        if ( _tablePath.empty() )
        {
            SW_LOG_ERROR_ID( "ElementStatusComponent.ElementStatusNoRule", "Element status '%#' has no rule table path - set Rule Table", _elementMaterial.c_str() );
            return;
        }
        // 새 테이블을 받기 전에 격자를 옛 테이블과 함께 쥔 채 둔다 — 받지 못하면 옛 상태 그대로다.
        shared_ptr<const ElementRuleCatalog> pTable = SharedAssetCache<ElementRuleCatalog>::acquire( _tablePath ).snapshot();
        if ( pTable == nullptr )
        {
            SW_LOG_ERROR_ID( "ElementStatusComponent.ElementRuleTableCould", "Element rule table %# could not be read", _tablePath.c_str() );
            return;
        }
        optional<ElementGrid> grid = ElementGrid::make( 1, 1, *pTable );
        if ( grid.has_value() == false )
            return; // 이유는 ElementGrid 가 남겼다
        _grid                          = std::move( grid );
        _pTable                        = std::move( pTable );
        const optional<int32> material = _pTable->findMaterial( _elementMaterial );
        if ( material.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ElementStatusComponent.ElementMaterialNotRule", "Element material '%#' is not in the rule table", _elementMaterial.c_str() );
            return; // 0 번 재질로 대신 서지 않는다
        }
        _grid->setMaterial( int2{ 0, 0 }, *material );
    }

    optional<ElementGrid> ElementStatusComponent::makeGrid() const
    {
        if ( _pTable == nullptr )
            return nullopt;
        return ElementGrid::make( 1, 1, *_pTable );
    }

    void ElementStatusComponent::onPostLoad()
    {
        Component::onPostLoad();
        rebuild();
    }

    void ElementStatusComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _grid.has_value() == false )
            rebuild();
        if ( _startStimulus.empty() == false )
            (void)applyStimulus( _startStimulus ); // 바뀐 것이 없거나 알 수 없는 자극이면 false 이고, 이때는 시작 상태 그대로 둔다
        (void)_restore.open( *this );              // 들고 있던 상태가 있으면 시작 상태를 덮는다
        publishSignal();
    }

    void ElementStatusComponent::serializeState( StateIO& io )
    {
        if ( _restore.writeBeforeOpen( io ) )
            return;
        io.reflected( *this );
        if ( io.valueMade( _grid, [this]()
        { return makeGrid(); } ) == false )
            return;
        io.end();
    }

    void ElementStatusComponent::onStateApplied( bool /*bRestored*/ )
    {
        publishSignal();
    }

    void ElementStatusComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _tableReload.isStale() )
            rebuild(); // 규칙 테이블 파일이 바뀌었으므로 새 테이블로 다시 만든다. 상태는 처음부터 시작한다
        if ( _grid.has_value() && _grid->update( context.getDeltaTime() ) > 0 )
            publishSignal();
    }

    bool ElementStatusComponent::applyStimulus( const hashed_string& stimulus )
    {
        if ( _grid.has_value() == false )
            return false;
        const optional<int32> found    = _grid->getTable().findStimulus( stimulus );
        const bool            bChanged = found.has_value() && _grid->applyStimulus( int2{ 0, 0 }, *found ) > 0;
        publishSignal();
        return bChanged;
    }

    bool ElementStatusComponent::hasStatus( const hashed_string& status ) const
    {
        if ( _grid.has_value() == false )
            return false;
        const optional<int32> found = _grid->getTable().findStatus( status );
        return found.has_value() && _grid->hasStatus( int2{ 0, 0 }, *found );
    }

    void ElementStatusComponent::setMaterial( const hashed_string& material )
    {
        _elementMaterial = material;
        rebuild();
        publishSignal();
    }

    void ElementStatusComponent::setTablePath( string_view path )
    {
        _tablePath = path;
        rebuild();
        publishSignal();
    }

    void ElementStatusComponent::publishSignal()
    {
        GimmickTriggerComponent* pTrigger = getOwner().getComponent<GimmickTriggerComponent>();
        if ( pTrigger != nullptr )
            pTrigger->setSignal( hasStatus( _signalStatus ) ? 1.0f : 0.0f );
    }
} // namespace sw
