#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Editor/Model/MatchModeEditModel.h"

namespace sw::editor
{
    namespace
    {
        struct MatchModeEditModelInternal
        {
            // 원소 · 칸 이름은 런타임 로더(`MatchModeCatalog::loadRoot`, 정의의 PROPERTY 이름)가 읽는 철자다.
            static constexpr const utf8* kModeElement             = "Mode";
            static constexpr const utf8* kIDAttribute             = "id";
            static constexpr const utf8* kMatchTimeLimitAttribute = "matchTimeLimit";

            static constexpr const utf8* kNewModeID           = "mode";
            static constexpr int64       kNewMatchTimeLimitMs = 1800000; ///< 앞 모드가 없을 때의 경기 시한(30 분)
        };
    } // namespace

    MatchModeEditModel::MatchModeEditModel( CommandStack& stack )
        : CatalogDomainEditModel{ stack, MatchModeCatalog::kAssetType, {} }
        , _catalog{}
        , _listModeElement{}
    {
    }

    bool MatchModeEditModel::loadRuntime( string_view text )
    {
        return _catalog.loadFromDetachedText( text, getSession().getKindLabel() );
    }

    void MatchModeEditModel::rebuildRows()
    {
        _listModeElement.clear();
        if ( isRuntimeLoaded() == false )
        {
            _catalog = MatchModeCatalog{};
            return;
        }
        collectChildren( getDocument().getParsed().getRootIndex(), MatchModeEditModelInternal::kModeElement, _listModeElement );
        if ( matchRuntimeCount( _listModeElement.size(), _catalog.getModes().size() ) == false )
            _listModeElement.clear();
    }

    bool MatchModeEditModel::addMode()
    {
        using Internal = MatchModeEditModelInternal;
        if ( isRuntimeLoaded() == false )
            return false;
        const vector<MatchModeDef>& listMode  = _catalog.getModes();
        const int64                 timeLimit = listMode.empty() ? Internal::kNewMatchTimeLimitMs : listMode.back()._matchTimeLimit.toMilliseconds();
        return addElement( getDocument().getParsed().getRootIndex(), Internal::kModeElement,
                           {
                               CatalogXMLNewAttribute{ Internal::kIDAttribute, makeUniqueText( _listModeElement, Internal::kIDAttribute, Internal::kNewModeID ) },
                               makeInteger( Internal::kMatchTimeLimitAttribute, timeLimit ),
        } );
    }

    bool MatchModeEditModel::removeMode( uint32 mode )
    {
        return mode < _listModeElement.size() && removeElement( _listModeElement[mode] );
    }

    void MatchModeEditModel::collectRatingWindows( uint32 mode, vector<float32>& outListWindow ) const
    {
        outListWindow.clear();
        if ( mode >= _catalog.getModes().size() )
            return;
        const MatchModeDef& def         = _catalog.getModes()[mode];
        const int32         secondCount = static_cast<int32>( def._maxWait.toSeconds() ); // 칸의 상한이 한 시간이라 표본은 3601 개를 넘지 않는다
        outListWindow.reserve( static_cast<size_t>( secondCount ) + 1 );
        for ( int32 second = 0; second <= secondCount; ++second )
        {
            outListWindow.push_back( static_cast<float32>( def.computeRatingWindow( Duration::fromSeconds( second ) ) ) );
        }
    }
} // namespace sw::editor
