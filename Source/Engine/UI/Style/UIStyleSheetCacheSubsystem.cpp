#include "pch.h"

#include "Engine/UI/Style/UIStyleSheetCacheSubsystem.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/Cache/BuiltInAssetCacheRegistry.h"
#include "Engine/Foundation/EngineSubsystemRegistration.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/UI/Style/UIStyleSheetAsset.h"

namespace sw
{
    namespace
    {
        expected<shared_ptr<const void>> parseSheet( string_view text, string_view path, const AssetComposeContext& context )
        {
            shared_ptr<UIStyleSheetAsset> sheet  = make_shared<UIStyleSheetAsset>();
            expected<void>                parsed = UIStyleSheetAsset::parse( text, path, context, *sheet );
            if ( parsed.has_value() == false )
                return unexpected( parsed.error() );
            return shared_ptr<const void>( std::move( sheet ) );
        }
    } // namespace
} // namespace sw

namespace sw
{
    UIStyleSheetCacheSubsystem::UIStyleSheetCacheSubsystem()
        : _cache{ "UIStyleSheet", "UI style sheet", &parseSheet }
        , _assetCacheRegistration{}
    {
    }

    UIStyleSheetCacheSubsystem::~UIStyleSheetCacheSubsystem() = default;

    SubsystemInitResult UIStyleSheetCacheSubsystem::initializeSubsystem()
    {
        _assetCacheRegistration = engine::getSubsystem<AssetManager>().registerAssetCache( &_cache, getAssetCacheReloadFunction<UITextAssetCache>() );
        return SubsystemInitResult::Succeeded;
    }

    void UIStyleSheetCacheSubsystem::shutdownSubsystem()
    {
        _assetCacheRegistration.reset();
        _cache.clear();
    }

    span<const utf8* const> UIStyleSheetCacheSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { AssetManager::kSubsystemName };
        return kArrDependency;
    }

    expected<shared_ptr<const UIStyleSheetAsset>> UIStyleSheetCacheSubsystem::acquire( string_view path )
    {
        return acquire( path, AssetTagSet{} );
    }

    expected<shared_ptr<const UIStyleSheetAsset>> UIStyleSheetCacheSubsystem::acquire( string_view path, const AssetTagSet& tagOverride )
    {
        return _cache.acquireAsset( path, tagOverride ).transform( []( const shared_ptr<const void>& pAsset )
        { return std::static_pointer_cast<const UIStyleSheetAsset>( pAsset ); } );
    }
} // namespace sw

namespace sw
{
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( UIStyleSheetCacheSubsystem, HostOnly, Process, Startup, (), SW_ENGINE_DEFAULT_FACTORY( UIStyleSheetCacheSubsystem ) );
} // namespace sw
