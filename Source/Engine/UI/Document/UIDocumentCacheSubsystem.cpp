#include "pch.h"

#include "Engine/UI/Document/UIDocumentCacheSubsystem.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/Cache/BuiltInAssetCacheRegistry.h"
#include "Engine/Foundation/EngineSubsystemRegistration.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/UI/Document/UIDocumentAsset.h"

namespace sw
{
    namespace
    {
        expected<shared_ptr<const void>> parseDocument( string_view text, string_view path, const AssetComposeContext& context )
        {
            shared_ptr<UIDocumentAsset> document = make_shared<UIDocumentAsset>();
            expected<void>              parsed   = UIDocumentAsset::parse( text, path, context, *document );
            if ( parsed.has_value() == false )
                return unexpected( parsed.error() );
            return shared_ptr<const void>( std::move( document ) );
        }
    } // namespace
} // namespace sw

namespace sw
{
    UIDocumentCacheSubsystem::UIDocumentCacheSubsystem()
        : _cache{ "UIDocument", "UI document", &parseDocument }
        , _assetCacheRegistration{}
    {
    }

    UIDocumentCacheSubsystem::~UIDocumentCacheSubsystem() = default;

    SubsystemInitResult UIDocumentCacheSubsystem::initializeSubsystem()
    {
        // 핫 리로드 · 종료 · 진단이 다른 에셋 캐시와 같은 길로 간다.
        _assetCacheRegistration = engine::getSubsystem<AssetManager>().registerAssetCache( &_cache, getAssetCacheReloadFunction<UITextAssetCache>() );
        return SubsystemInitResult::Succeeded;
    }

    void UIDocumentCacheSubsystem::shutdownSubsystem()
    {
        _assetCacheRegistration.reset();
        _cache.clear();
    }

    span<const utf8* const> UIDocumentCacheSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { AssetManager::kSubsystemName };
        return kArrDependency;
    }

    expected<shared_ptr<const UIDocumentAsset>> UIDocumentCacheSubsystem::acquire( string_view path )
    {
        return acquire( path, AssetTagSet{} );
    }

    expected<shared_ptr<const UIDocumentAsset>> UIDocumentCacheSubsystem::acquire( string_view path, const AssetTagSet& tagOverride )
    {
        return _cache.acquireAsset( path, tagOverride ).transform( []( const shared_ptr<const void>& pAsset )
        { return std::static_pointer_cast<const UIDocumentAsset>( pAsset ); } );
    }
} // namespace sw

namespace sw
{
    // UI 문서 · 스타일 시트 캐시 — 화면 스택 · 오프스크린 화면 · 테마 · 에디터 미리보기가 같이 읽는 에셋 캐시라 화면 스택 앞에 따로 선다.
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( UIDocumentCacheSubsystem, HostOnly, Process, Startup, (), SW_ENGINE_DEFAULT_FACTORY( UIDocumentCacheSubsystem ) );
} // namespace sw
