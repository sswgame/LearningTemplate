#include "pch.h"

#include "Engine/UI/Document/UIDocumentCacheSubsystem.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Asset/Cache/BuiltInAssetCacheRegistration.h"
#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Style/UIStyleSheetAsset.h"

namespace sw
{
    namespace
    {
        /** @brief 글을 @p TAsset 으로 파싱해 형식 지운 에셋으로 돌려줍니다(문서 · 시트의 `parse` 가 같은 서명이다). */
        template <typename TAsset>
        expected<shared_ptr<const void>> parseTextAsset( string_view text, string_view path, const AssetComposeContext& context )
        {
            shared_ptr<TAsset> asset  = make_shared<TAsset>();
            expected<void>     parsed = TAsset::parse( text, path, context, *asset );
            if ( parsed.has_value() == false )
                return unexpected( parsed.error() );
            return shared_ptr<const void>( std::move( asset ) );
        }
    } // namespace
} // namespace sw

namespace sw
{
    UIDocumentCacheSubsystem::UIDocumentCacheSubsystem()
        : _documents{ "UIDocument", "UI document", &parseTextAsset<UIDocumentAsset> }
        , _styleSheets{ "UIStyleSheet", "UI style sheet", &parseTextAsset<UIStyleSheetAsset> }
        , _documentRegistration{}
        , _styleSheetRegistration{}
    {
    }

    UIDocumentCacheSubsystem::~UIDocumentCacheSubsystem() = default;

    SubsystemInitResult UIDocumentCacheSubsystem::initializeSubsystem()
    {
        // 핫 리로드 · 종료 · 진단이 다른 에셋 캐시와 같은 길로 간다.
        AssetManager& assetManager = engine::getSubsystem<AssetManager>();
        _documentRegistration      = assetManager.registerAssetCache( &_documents, getAssetCacheReloadFunction<UITextAssetCache>() );
        _styleSheetRegistration    = assetManager.registerAssetCache( &_styleSheets, getAssetCacheReloadFunction<UITextAssetCache>() );
        return SubsystemInitResult::Succeeded;
    }

    void UIDocumentCacheSubsystem::shutdownSubsystem()
    {
        _documentRegistration.reset();
        _styleSheetRegistration.reset();
        _documents.clear();
        _styleSheets.clear();
    }

    span<const utf8* const> UIDocumentCacheSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { AssetManager::kSubsystemName };
        return kArrDependency;
    }

    expected<shared_ptr<const UIDocumentAsset>> UIDocumentCacheSubsystem::acquireDocument( string_view path )
    {
        return acquireDocument( path, AssetTagSet{} );
    }

    expected<shared_ptr<const UIDocumentAsset>> UIDocumentCacheSubsystem::acquireDocument( string_view path, const AssetTagSet& tagOverride )
    {
        return _documents.acquireAsset( path, tagOverride ).transform( []( const shared_ptr<const void>& pAsset )
        { return std::static_pointer_cast<const UIDocumentAsset>( pAsset ); } );
    }

    expected<shared_ptr<const UIStyleSheetAsset>> UIDocumentCacheSubsystem::acquireStyleSheet( string_view path )
    {
        return acquireStyleSheet( path, AssetTagSet{} );
    }

    expected<shared_ptr<const UIStyleSheetAsset>> UIDocumentCacheSubsystem::acquireStyleSheet( string_view path, const AssetTagSet& tagOverride )
    {
        return _styleSheets.acquireAsset( path, tagOverride ).transform( []( const shared_ptr<const void>& pAsset )
        { return std::static_pointer_cast<const UIStyleSheetAsset>( pAsset ); } );
    }
} // namespace sw

namespace sw
{
    // UI 문서 · 스타일 시트 캐시 — 화면 스택 · 오프스크린 화면 · 테마 · 에디터 미리보기가 같이 읽는 에셋 캐시라 화면 스택 앞에 따로 선다.
    SW_ENGINE_SUBSYSTEM_SLOT( UIDocumentCacheSubsystem );
    SW_ENGINE_SUBSYSTEM( UIDocumentCacheSubsystem, Startup, engine::kDefaultSubsystemFactory );
} // namespace sw
