#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/SideScrollConquest/Editor/Model/ConquestMapEditModel.h"

#include "Core/Math/MathUtil.h"

namespace sw::editor
{
    namespace
    {
        struct ConquestMapEditModelInternal
        {
            // 원소 · 칸 이름은 런타임 로더(`ConquestCatalog::loadSite`, `ConquestSiteDef` 의 PROPERTY 이름)가 읽는 철자다.
            static constexpr const utf8* kSiteElement = "Site";
            static constexpr const utf8* kXAttribute  = "x";
        };
    } // namespace

    ConquestMapEditModel::ConquestMapEditModel( CommandStack& stack, CatalogDocument::InteractionDelegate readInteraction )
        : CatalogRuntimeEditModel<ConquestCatalog>{ stack, std::move( readInteraction ) }
        , _listSiteElement{}
    {
    }

    void ConquestMapEditModel::rebuildRows()
    {
        _listSiteElement.clear();
        if ( isRuntimeLoaded() == false )
            return;
        collectChildren( getDocument().getParsed().getRootIndex(), ConquestMapEditModelInternal::kSiteElement, _listSiteElement );
        if ( matchRuntimeCount( _listSiteElement.size(), _runtime.getSites().size() ) == false )
            _listSiteElement.clear();
    }

    float2 ConquestMapEditModel::computeFrontRange() const
    {
        const vector<ConquestSiteDef>& listSite = _runtime.getSites();
        if ( listSite.empty() )
            return float2{ 0.0f, 0.0f };
        float2 range{ listSite.front()._x, listSite.front()._x };
        for ( const ConquestSiteDef& site : listSite )
        {
            range._x = MathUtil::min( range._x, site._x - site._captureRadius );
            range._y = MathUtil::max( range._y, site._x + site._captureRadius );
        }
        return range;
    }

    bool ConquestMapEditModel::setSitePosition( uint32 site, float32 x )
    {
        if ( site >= _listSiteElement.size() || x == _runtime.getSites()[site]._x )
            return false;
        return setAttributes( _listSiteElement[site], { makeNumber( ConquestMapEditModelInternal::kXAttribute, x ) } );
    }
} // namespace sw::editor
