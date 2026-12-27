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
        , _siteElements{}
    {
    }

    void ConquestMapEditModel::rebuildRows()
    {
        _siteElements.clear();
        if ( isRuntimeLoaded() == false )
            return;
        collectChildren( getDocument().getParsed().getRootIndex(), ConquestMapEditModelInternal::kSiteElement, _siteElements );
        if ( matchRuntimeCount( _siteElements.size(), _runtime.getSites().size() ) == false )
            _siteElements.clear();
    }

    float2 ConquestMapEditModel::computeFrontRange() const
    {
        const vector<ConquestSiteDef>& sites = _runtime.getSites();
        if ( sites.empty() )
            return float2{ 0.0f, 0.0f };
        float2 range{ sites.front()._x, sites.front()._x };
        for ( const ConquestSiteDef& site : sites )
        {
            range._x = MathUtil::min( range._x, site._x - site._captureRadius );
            range._y = MathUtil::max( range._y, site._x + site._captureRadius );
        }
        return range;
    }

    bool ConquestMapEditModel::setSitePosition( uint32 site, float32 x )
    {
        if ( site >= _siteElements.size() || x == _runtime.getSites()[site]._x )
            return false;
        return setAttributes( _siteElements[site], { makeNumber( ConquestMapEditModelInternal::kXAttribute, x ) } );
    }
} // namespace sw::editor
