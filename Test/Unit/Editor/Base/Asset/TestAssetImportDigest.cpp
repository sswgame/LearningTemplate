// AssetImportPipeline — 원본이 사라진 스탬프 줄의 결과(파일 · 옆 폴더)를 지우는지, 어긋난 원본을 DDC 에서 받는지. 가짜 임포터가 원본 하나를 결과 파일과 옆 폴더 하나로 쓴다.
#include "pch.h"

#define SW_TEST_INTERNAL // 기동 설정(`EngineDefaultAssetsSubsystem`)을 엔진 범위에서 직접 읽는다

#include "Core/Base/atomic.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"

#include "Editor/Base/Asset/AssetImportPipeline.h"
#include "Editor/Base/Asset/LipSyncImporter.h"
#include "Editor/Base/Config/EditorPaths.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/Cook/CookRecord.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetGUID.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"
#include "Engine/Data/Serialization/Reference/AssetMeta.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Asset/Cook/DerivedDataCacheTestAccess.h"
#include "Unit/Engine/Data/Content/ScopedAssetIndex.h"
#include "Unit/Engine/Data/Serialization/Reference/AssetMetaTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

namespace sw::editor
{
    /** @struct AssetImportSummaryTestAccess @brief `AssetImportSummary` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetImportSummaryTestAccess
    {
        static bool isClean( const AssetImportSummary& self ) { return self._listProblem.empty(); }
    };
} // namespace sw::editor

SW_TEST_FILE_BEGIN( TestAssetImportDigest )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct AssetImportPipelineTestAccess @brief `AssetImportPipeline` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct AssetImportPipelineTestAccess
    {
        static constexpr const utf8* kImportAllWithCache = "importAllWithCache";

        static constexpr const utf8* kImportSources = "importSources";

        static AssetImportSummary importAll( const AbsolutePath& contentRoot, const AssetImportPipeline::ISourceImporter& importer, WriteMode mode, TaskSubsystem* pTaskManager, const DerivedDataCache& derivedDataCache ) { return test::ReflectedMethod<AssetImportSummary( const AbsolutePath&, const AssetImportPipeline::ISourceImporter&, WriteMode, TaskSubsystem*, const DerivedDataCache& )>::callStatic<AssetImportPipeline>( kImportAllWithCache, contentRoot, importer, mode, pTaskManager, derivedDataCache ); }
        static AssetImportSummary importSources( const AbsolutePath& contentRoot, const AssetImportPipeline::ISourceImporter& importer, const vector<string>& listAssetPath, TaskSubsystem* pTaskManager, const DerivedDataCache& derivedDataCache, const AssetImportControl* pControl = nullptr ) { return test::ReflectedMethod<AssetImportSummary( const AbsolutePath&, const AssetImportPipeline::ISourceImporter&, const vector<string>&, TaskSubsystem*, const DerivedDataCache&, const AssetImportControl* )>::callStatic<AssetImportPipeline>( kImportSources, contentRoot, importer, listAssetPath, pTaskManager, derivedDataCache, pControl ); }
    };

    /** @brief 부모 폴더를 만들고 글을 씁니다. */
    bool writeText( const AbsolutePath& path, string_view text )
    {
        return FileUtil::writeFile( path, text ).has_value();
    }

    /** @brief 임시 체크아웃 `<scratch>/<name>` 의 콘텐츠 뿌리(`Content`)입니다. 원본은 도메인 폴더의 `raw` 에 둔다(`makeSourcePath`). 지울 때는 부모 폴더를 지운다. */
    AbsolutePath makeContentRoot( string_view name )
    { return test::TestRunner::makeScratchPath( name ).join( constant::path::kContentFolder ); }

    /** @brief 결과 id @p assetID 를 내는 원본 `raw/<assetID>` 의 자리입니다. */
    AbsolutePath makeSourcePath( const AbsolutePath& contentRoot, string_view assetID )
    { return AssetPaths::joinContentPath( contentRoot, PathUtil::joinPath( AssetPaths::getDomainName( AssetDomainRole::ImportSource ), assetID ) ); }

    /** @brief 결과 id @p assetID 의 자리입니다. */
    AbsolutePath makeOutputPath( const AbsolutePath& contentRoot, string_view assetID )
    { return AssetPaths::joinContentPath( contentRoot, assetID ); }

    /** @brief 원본 `raw/<x>/things/<y>.src` 를 `<x>/things/<y>.out` 과 옆 폴더 `things/<y>/side.txt` 로 쓰는 임포터입니다(정체성 규칙에 없는 폴더라 원본 도메인이다). */
    class FakeThingImporter : public AssetImportPipeline::ISourceImporter
    {
    public:
        explicit FakeThingImporter( string params = "default" )
            : _params{ std::move( params ) }
        {
        }

        string_view  getSourceFolderName() const override { return "things"; }
        string_view  getDigestHeader() const override { return "fake-things 1"; }
        string_view  getImportedLabel() const override { return "thing"; }
        bool         isSourceFile( string_view path ) const override { return PathUtil::hasAnyExtension( path, { ".src", ".alt" } ); }
        AbsolutePath makeImportedPath( const AbsolutePath& contentRoot, const AbsolutePath& sourcePath ) const override { return AssetImportPipeline::makeImportedPath( contentRoot, sourcePath, "things", ".out" ); }
        /** @brief 곁 파일 `<y>.extra`(선택)도 해시에 섞고 입력으로 적는다 — 높이장 구멍 마스크 · 채널 팩 입력의 자리다. */
        uint64 computeSourceHash( const AbsolutePath& sourcePath, string_view /*assetPath*/, AssetImportInputList& outInput ) const override
        {
            const AbsolutePath extraPath = sourcePath.removeExtension().appendSuffix( ".extra" );
            outInput._listFile.push_back( extraPath );
            const expected<uint64> sourceHash = AssetImportPipeline::computeFileHash( sourcePath );
            const expected<uint64> extraHash  = AssetImportPipeline::computeFileHash( extraPath );
            if ( sourceHash.has_value() == false || extraHash.has_value() == false )
                return 0; // 읽지 못한 입력은 원본을 읽지 못한 것이다(임포터들과 같은 규약)
            return Hasher{}.add( *sourceHash ).add( _params, TextCase::Exact ).add( *extraHash ).finish();
        }
        uint64 findCodeDigest() const override { return 1; }
        void   collectImportedFiles( const AbsolutePath& importedPath, vector<AbsolutePath>& outListPath ) const override
        {
            for ( const AbsolutePath& path : { importedPath, importedPath.removeExtension().join( "side.txt" ) } )
            {
                if ( FileUtil::isRegularFile( path ) )
                    outListPath.push_back( path );
            }
        }
        uint32 getImportCount() const { return _importCount.load(); }
        bool   importSource( const AbsolutePath& /*sourcePath*/, const AbsolutePath& importedPath, string_view /*assetPath*/ ) const override
        {
            _importCount.fetch_add( 1 );
            StringBuilder<constant::buffer::kMax256> textBuilder;
            textBuilder.appendFormat( "out:%#", _params );
            return writeText( importedPath, textBuilder.view() ) && writeText( importedPath.removeExtension().join( "side.txt" ), "side" );
        }

    private:
        string                 _params;           ///< 원본 해시에 섞는 규칙 글(DDC 키를 가른다)
        mutable atomic<uint32> _importCount{ 0 }; ///< 테스트 계수 — 임포터가 불린 수(병렬 임포트에서도 센다)
    };

    /** @brief 다른 에셋 하나(몸 메시의 자리)를 입력으로 읽는다고 적는 임포터입니다. */
    class AssetInputImporter final : public FakeThingImporter
    {
    public:
        explicit AssetInputImporter( string reference )
            : _reference{ std::move( reference ) }
        {
        }
        uint64 computeSourceHash( const AbsolutePath& sourcePath, string_view assetPath, AssetImportInputList& outInput ) const override
        {
            outInput.addAsset( _reference );
            return FakeThingImporter::computeSourceHash( sourcePath, assetPath, outInput );
        }

    private:
        string _reference; ///< 입력 에셋의 id
    };

    /** @brief 임포트하는 동안 원본이 바뀌는 것을 흉내 냅니다 — 결과를 쓴 뒤 원본에 다른 글을 씁니다(한 번만). */
    class EditedSourceImporter final : public FakeThingImporter
    {
    public:
        bool importSource( const AbsolutePath& sourcePath, const AbsolutePath& importedPath, string_view assetPath ) const override
        {
            const bool bImported = FakeThingImporter::importSource( sourcePath, importedPath, assetPath );
            return bImported && ( getImportCount() > 1 || writeText( sourcePath, "edited while importing" ) );
        }
    };

    /** @brief 이름이 `needs_` 로 시작하는 원본은 다른 원본의 결과를 읽는다고 답하고, 임포트한 순서를 적습니다(직렬 실행). */
    class OrderedThingImporter final : public FakeThingImporter
    {
    public:
        bool hasOrderDependency( const AbsolutePath& sourcePath, string_view /*assetPath*/ ) const override { return StringUtil::startsWith( PathUtil::getFileNamePart( sourcePath.str() ), "needs_" ); }
        bool importSource( const AbsolutePath& sourcePath, const AbsolutePath& importedPath, string_view assetPath ) const override
        {
            _listOrder.push_back( string( PathUtil::getFileNamePart( sourcePath.str() ) ) );
            return FakeThingImporter::importSource( sourcePath, importedPath, assetPath );
        }
        const vector<string>& getOrder() const { return _listOrder; }

    private:
        mutable vector<string> _listOrder; ///< 테스트 기록 — 작업 시스템 없이(한 스레드) 돈다
    };

    /** @brief 임포트하는 동안 같은 원본 폴더의 다른 원본을 따로 임포트합니다 — 에디터 핫 리로드와 겹친 `App --import-*` 의 자리입니다(한 번만). */
    class OverlappingImporter final : public FakeThingImporter
    {
    public:
        OverlappingImporter( const AbsolutePath& root, const DerivedDataCache& cache )
            : _root{ root }
            , _cache{ cache }
        {
        }
        bool importSource( const AbsolutePath& sourcePath, const AbsolutePath& importedPath, string_view assetPath ) const override
        {
            const FakeThingImporter other;
            const bool              bOther = AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importSources( _root, other, vector<string>{ "raw/game/pack/things/b.src" }, nullptr, _cache ) );
            return bOther && FakeThingImporter::importSource( sourcePath, importedPath, assetPath );
        }

    private:
        const AbsolutePath&     _root;
        const DerivedDataCache& _cache;
    };

    /** @brief 정체성 규칙(`Config/Dev/AssetIdentity.json`)이 아는 자리 `raw/<x>/textures/<y>.png` → `<x>/textures/<y>.dds` 에 쓰는 임포터입니다. 산출물 표 줄이 생긴다. */
    class TextureFolderImporter final : public FakeThingImporter
    {
    public:
        string_view  getSourceFolderName() const override { return "textures"; }
        bool         isSourceFile( string_view path ) const override { return PathUtil::hasExtension( path, ".png" ); }
        AbsolutePath makeImportedPath( const AbsolutePath& contentRoot, const AbsolutePath& sourcePath ) const override { return AssetImportPipeline::makeImportedPath( contentRoot, sourcePath, "textures", ".dds" ); }
    };

    /** @brief 같은 텍스처 원본에서 정체성이 없는 형식 변형(`<y>.astc.dds`, `AssetIdentity.json` 의 `_listSkipPattern`)을 내는 임포터입니다. */
    class TextureVariantFolderImporter final : public FakeThingImporter
    {
    public:
        string_view  getSourceFolderName() const override { return "textures"; }
        string_view  getDigestFileName() const override { return "import.astc.stamp"; }
        bool         isSourceFile( string_view path ) const override { return PathUtil::hasExtension( path, ".png" ); }
        AbsolutePath makeImportedPath( const AbsolutePath& contentRoot, const AbsolutePath& sourcePath ) const override { return AssetImportPipeline::makeImportedPath( contentRoot, sourcePath, "textures", ".astc.dds" ); }
    };

    /** @brief 모델처럼 원본에서 이미지 `raw/game/pack/textures/a/bark.png` 를 꺼내고 그것을 제 결과로 세는 임포터입니다. 이름이 겹치면 진다. */
    class ExtractedImageImporter final : public FakeThingImporter
    {
    public:
        explicit ExtractedImageImporter( const AbsolutePath& root )
            : _root{ root }
            , _imagePath{ makeSourcePath( root, "game/pack/textures/a/bark.png" ) }
        {
        }
        bool isImportedPathEmbedded() const override { return true; } // 꺼낸 이미지는 결과 폴더 밖이라 덩어리 이름이 에셋 id 다
        void collectImportedFiles( const AbsolutePath& importedPath, vector<AbsolutePath>& outListPath ) const override
        {
            FakeThingImporter::collectImportedFiles( importedPath, outListPath );
            if ( FileUtil::isRegularFile( _imagePath ) && AssetImportPipeline::isExtractedSource( _imagePath ) )
                outListPath.push_back( _imagePath );
        }
        bool importSource( const AbsolutePath& sourcePath, const AbsolutePath& importedPath, string_view assetPath ) const override
        {
            if ( AssetImportPipeline::isExtractedSourceTaken( _root, _imagePath, "image" ) || FakeThingImporter::importSource( sourcePath, importedPath, assetPath ) == false )
                return false;
            const string imageID = AssetPaths::toContentAssetID( EditorPaths::findContentRootOf( _imagePath ).value_or( _root ), _imagePath.str() ); // `isExtractedSource` 가 견주는 id
            return writeText( _imagePath, "image" ) && AssetMeta::saveSidecar( _imagePath, AssetGUID::fromName( imageID ) );
        }

    private:
        AbsolutePath _root;
        AbsolutePath _imagePath;
    };

    /** @brief 같은 원본(`raw/game/pack/things/a.src`)을 둔 새 체크아웃의 콘텐츠 뿌리입니다(결과 · 스탬프 없음). */
    AbsolutePath makeCheckout( string_view name )
    {
        const AbsolutePath root = makeContentRoot( name );
        (void)writeText( makeSourcePath( root, "game/pack/things/a.src" ), "a" );
        return root;
    }
} // namespace

/**
 * @brief [AssetImportDigestTest] 원본을 지우고 다시 임포트하면 그 결과 파일과 옆 폴더가 지워지고 남은 원본의 결과는 그대로인지 검증
 * @details 남겨 두면 지운 원본을 아직 가리키는 코드가 남은 결과를 읽어 숨는다.
 */
SW_TEST_CASE( AssetImportDigestTest, RemovingASourceRemovesItsResult )
{
    const AbsolutePath root = makeContentRoot( "AssetImportDigestOrphan" );
    SW_REQUIRE_TRUE( writeText( makeSourcePath( root, "game/pack/things/gone.src" ), "a" ) );
    SW_REQUIRE_TRUE( writeText( makeSourcePath( root, "game/pack/things/kept.src" ), "b" ) );
    const FakeThingImporter importer;
    const DerivedDataCache  cache = DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
        DerivedDataLayer{ test::TestRunner::makeScratchPath( "ImportDDC" ), DerivedDataAccess::ReadWrite }
    } ); // 프로젝트 DDC 에 쓰지 않는다
    SW_REQUIRE_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache ) ) );
    SW_REQUIRE_TRUE( FileUtil::exists( makeOutputPath( root, "game/pack/things/gone.out" ) ) );
    SW_REQUIRE_TRUE( FileUtil::exists( makeOutputPath( root, "game/pack/things/gone/side.txt" ) ) );

    SW_REQUIRE_TRUE( FileUtil::removeFile( makeSourcePath( root, "game/pack/things/gone.src" ) ).has_value() );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache ) ) );
    SW_EXPECT_FALSE( FileUtil::exists( makeOutputPath( root, "game/pack/things/gone.out" ) ) );
    SW_EXPECT_FALSE( FileUtil::exists( makeOutputPath( root, "game/pack/things/gone" ) ) );
    SW_EXPECT_TRUE( FileUtil::exists( makeOutputPath( root, "game/pack/things/kept.out" ) ) );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::CheckOnly, nullptr, cache ) ) );

    SW_EXPECT_TRUE( FileUtil::removeFolder( root.getParent() ).has_value() );
}

/**
 * @brief [AssetImportDigestTest] 원본 폴더(`raw`)를 받지 않은 도메인의 커밋한 결과와 장부 줄을 전체 임포트가 지우지 않는지 검증 — 다른 도메인의 원본이 있어도 같다
 * @details 장부 폴더를 되찾는 길이 모든 줄을 원본이 사라진 줄로 읽으면 산출물과 장부가 통째로 지워진다. 원본을 되돌린 뒤 대조가 깨끗하면 장부 줄이 남은 것이다.
 */
SW_TEST_CASE( AssetImportDigestTest, MissingSourceTreeKeepsCommittedResults )
{
    const AbsolutePath root = makeContentRoot( "AssetImportDigestNoSourceTree" );
    SW_REQUIRE_TRUE( writeText( makeSourcePath( root, "game/pack/things/a.src" ), "a" ) );
    SW_REQUIRE_TRUE( writeText( makeSourcePath( root, "engine/things/b.src" ), "b" ) );
    const FakeThingImporter importer;
    const DerivedDataCache  cache = DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
        DerivedDataLayer{ test::TestRunner::makeScratchPath( "ImportDDC" ), DerivedDataAccess::ReadWrite }
    } );
    SW_REQUIRE_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache ) ) );
    SW_REQUIRE_EQUAL( 2u, importer.getImportCount() );

    SW_REQUIRE_TRUE( FileUtil::removeFolder( AssetPaths::joinContentPath( root, "raw/game" ) ).has_value() );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache ) ) );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::CheckOnly, nullptr, cache ) ) );
    SW_EXPECT_TRUE( FileUtil::exists( makeOutputPath( root, "game/pack/things/a.out" ) ) );
    SW_EXPECT_TRUE( FileUtil::exists( makeOutputPath( root, "game/pack/things/a/side.txt" ) ) );

    SW_REQUIRE_TRUE( writeText( makeSourcePath( root, "game/pack/things/a.src" ), "a" ) );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::CheckOnly, nullptr, cache ) ) ); // 장부 줄이 지워졌으면 "스탬프에 없습니다"

    SW_EXPECT_TRUE( FileUtil::removeFolder( root.getParent() ).has_value() );
}

/**
 * @brief [AssetImportDigestTest] 원본을 지워도 임포터가 자기 결과라고 답하지 않은 파일(같은 이름 폴더의 손 데이터)은 남는지 검증
 */
SW_TEST_CASE( AssetImportDigestTest, RemovingASourceKeepsFilesTheImporterDoesNotOwn )
{
    const AbsolutePath root = makeContentRoot( "AssetImportDigestHandFile" );
    SW_REQUIRE_TRUE( writeText( makeSourcePath( root, "game/pack/things/gone.src" ), "a" ) );
    const FakeThingImporter importer;
    const DerivedDataCache  cache = DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
        DerivedDataLayer{ test::TestRunner::makeScratchPath( "ImportDDC" ), DerivedDataAccess::ReadWrite }
    } );
    SW_REQUIRE_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache ) ) );
    SW_REQUIRE_TRUE( writeText( makeOutputPath( root, "game/pack/things/gone/hand.txt" ), "hand" ) ); // 커밋한 손 데이터 — 결과가 아니다

    SW_REQUIRE_TRUE( FileUtil::removeFile( makeSourcePath( root, "game/pack/things/gone.src" ) ).has_value() );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache ) ) );
    SW_EXPECT_FALSE( FileUtil::exists( makeOutputPath( root, "game/pack/things/gone.out" ) ) );
    SW_EXPECT_FALSE( FileUtil::exists( makeOutputPath( root, "game/pack/things/gone/side.txt" ) ) );
    SW_EXPECT_TRUE( FileUtil::exists( makeOutputPath( root, "game/pack/things/gone/hand.txt" ) ) );

    SW_EXPECT_TRUE( FileUtil::removeFolder( root.getParent() ).has_value() );
}

/**
 * @brief [AssetImportDigestTest] 결과 자리에 정체성(곁 `.meta`)을 든 손 파일이 있으면 덮지 않고 거절하며, 허락받아 지운 뒤에는 임포트하는지 검증
 * @details 언리얼 임포트의 덮어쓰기 확인 자리다. 원본이 사라진 결과를 거둘 때도 정체성을 든 파일은 지우지 않는다.
 */
SW_TEST_CASE( AssetImportDigestTest, ImportAsksBeforeOverwritingFilesWithOwnIdentity )
{
    const DerivedDataCache  cache    = DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
        DerivedDataLayer{ test::TestRunner::makeScratchPath( "ImportDDCOverwrite" ), DerivedDataAccess::ReadWrite }
    } );
    const AbsolutePath      root     = makeCheckout( "ImportOverwriteRefused" );
    const AbsolutePath      handPath = makeOutputPath( root, "game/pack/things/a.out" );
    const FakeThingImporter importer;
    SW_REQUIRE_TRUE( writeText( handPath, "hand" ) );
    SW_REQUIRE_TRUE( writeText( AssetMeta::makePath( handPath ), "<meta/>" ) ); // 곁 `.meta` 가 있으면 정체성을 든 손 에셋이다 — 내용은 보지 않는다

    const AssetImportSummary refused = AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache );
    SW_EXPECT_FALSE( AssetImportSummaryTestAccess::isClean( refused ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, refused._listOverwriteRefused.size() );
    SW_EXPECT_EQUAL( string( "raw/game/pack/things/a.src" ), refused._listOverwriteRefused[0]._assetPath );
    SW_EXPECT_EQUAL( 0u, importer.getImportCount() );
    string text;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( handPath, text ).has_value() );
    SW_EXPECT_EQUAL( string( "hand" ), text );

    // 덮으라는 답 — 손 파일과 곁 `.meta` 를 지우면 다음 임포트가 그 자리에 산출물을 쓴다(스탬프 줄이 없어 다시 돈다)
    SW_REQUIRE_TRUE( AssetImportPipeline::removeOverwriteTargets( refused._listOverwriteRefused[0]._listTarget ) );
    SW_EXPECT_FALSE( FileUtil::exists( AssetMeta::makePath( handPath ) ) );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache ) ) );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( handPath, text ).has_value() );
    SW_EXPECT_EQUAL( string( "out:default" ), text );

    // 원본이 사라져도 옆 폴더에 둔 정체성을 든 파일은 남는다
    const AbsolutePath sidePath = makeOutputPath( root, "game/pack/things/a/side.txt" );
    SW_REQUIRE_TRUE( writeText( AssetMeta::makePath( sidePath ), "<meta/>" ) );
    SW_REQUIRE_TRUE( FileUtil::removeFile( makeSourcePath( root, "game/pack/things/a.src" ) ).has_value() );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache ) ) );
    SW_EXPECT_FALSE( FileUtil::exists( handPath ) );
    SW_EXPECT_TRUE( FileUtil::exists( sidePath ) );

    SW_EXPECT_TRUE( FileUtil::removeFolder( root.getParent() ).has_value() );
}

/**
 * @brief [AssetImportDigestTest] 다른 체크아웃이 임포트해 DDC 에 넣은 원본은 새 체크아웃에서 임포터를 부르지 않고 같은 결과(파일 · 옆 폴더)로 받는다
 */
SW_TEST_CASE( AssetImportDigestTest, StaleSourceIsServedFromCache )
{
    const DerivedDataCache  cache     = DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
        DerivedDataLayer{ test::TestRunner::makeScratchPath( "ImportDDC" ), DerivedDataAccess::ReadWrite }
    } );
    const AbsolutePath      firstRoot = makeCheckout( "ImportCacheFirst" );
    const FakeThingImporter first;
    SW_REQUIRE_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( firstRoot, first, WriteMode::Apply, nullptr, cache ) ) );
    SW_REQUIRE_EQUAL( 1u, first.getImportCount() );

    const AbsolutePath       secondRoot = makeCheckout( "ImportCacheSecond" );
    const FakeThingImporter  second;
    const AssetImportSummary summary = AssetImportPipelineTestAccess::importAll( secondRoot, second, WriteMode::Apply, nullptr, cache );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( summary ) );
    SW_EXPECT_EQUAL( 0u, second.getImportCount() );
    SW_EXPECT_EQUAL( 1u, summary._importedCount );
    string text;
    SW_EXPECT_TRUE( FileUtil::readTextFile( makeOutputPath( secondRoot, "game/pack/things/a.out" ), text ).has_value() && text == "out:default" );
    SW_EXPECT_TRUE( FileUtil::readTextFile( makeOutputPath( secondRoot, "game/pack/things/a/side.txt" ), text ).has_value() && text == "side" );
    // 받은 결과로 스탬프도 맞았다 — 다음 대조는 깨끗하다.
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( secondRoot, second, WriteMode::CheckOnly, nullptr, cache ) ) );
}

/**
 * @brief [AssetImportDigestTest] DDC 에서 되살리는 길도 꺼낸 이미지 자리의 손 텍스처를 덮지 않는다 — 임포트로 넘기고 임포터가 이름 충돌로 진다
 * @details 음성 대조: 손 텍스처는 이 원본의 결과가 아니라 앞 판 목록에도 거절 목록에도 없어, 다른 체크아웃이 채운 DDC 를 받으면 조용히 덮였다. 임포터를 바로 부르는 테스트는 이 길을 지나지 않는다.
 */
SW_TEST_CASE( AssetImportDigestTest, CacheRestoreNeverOverwritesHandTextures )
{
    const DerivedDataCache cache     = DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
        DerivedDataLayer{ test::TestRunner::makeScratchPath( "ImportDDCHandTexture" ), DerivedDataAccess::ReadWrite }
    } );
    const AbsolutePath     firstRoot = makeCheckout( "ImportHandTextureFirst" );
    SW_REQUIRE_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( firstRoot, ExtractedImageImporter{ firstRoot }, WriteMode::Apply, nullptr, cache ) ) );

    // 양성 대조 — 자리가 비어 있으면 임포터 없이 DDC 의 이미지를 받는다
    const AbsolutePath           cleanRoot = makeCheckout( "ImportHandTextureClean" );
    const ExtractedImageImporter clean{ cleanRoot };
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( cleanRoot, clean, WriteMode::Apply, nullptr, cache ) ) );
    SW_EXPECT_EQUAL( 0u, clean.getImportCount() );
    SW_EXPECT_TRUE( FileUtil::exists( makeSourcePath( cleanRoot, "game/pack/textures/a/bark.png" ) ) );

    struct HandCase
    {
        const utf8* _pCheckout;
        const utf8* _pHandID;
        bool        _bMeta;
    };
    const HandCase arrCase[]{
        {   "ImportHandTextureMeta", "game/pack/textures/a/bark.png",  true},
        { "ImportHandTextureNoMeta", "game/pack/textures/a/bark.png", false},
        {"ImportHandTextureSibling", "game/pack/textures/a/bark.tga",  true}  // 확장자만 달라도 같은 `bark.dds` 가 된다
    };
    SW_EXPECT_LOG( "AssetImportDigest.CacheEntryNotRestored" );
    for ( const HandCase& hand : arrCase )
    {
        const AbsolutePath root     = makeCheckout( hand._pCheckout );
        const AbsolutePath handPath = makeSourcePath( root, hand._pHandID );
        SW_REQUIRE_TRUE( writeText( handPath, "hand" ) );
        SW_REQUIRE_TRUE( hand._bMeta == false || AssetMeta::saveSidecar( handPath, AssetGUID::create() ) );
        const ExtractedImageImporter importer{ root };
        SW_EXPECT_FALSE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache ) ) );
        SW_EXPECT_EQUAL( 0u, importer.getImportCount() );
        string text;
        SW_REQUIRE_TRUE( FileUtil::readTextFile( handPath, text ).has_value() );
        SW_EXPECT_EQUAL( string( "hand" ), text );
        SW_EXPECT_FALSE( FileUtil::exists( makeOutputPath( root, "game/pack/things/a.out" ) ) ); // 반쪽 판을 남기지 않는다
        SW_EXPECT_TRUE( FileUtil::removeFolder( root.getParent() ).has_value() );
    }
    SW_EXPECT_TRUE( FileUtil::removeFolder( firstRoot.getParent() ).has_value() );
    SW_EXPECT_TRUE( FileUtil::removeFolder( cleanRoot.getParent() ).has_value() );
}

/**
 * @brief [AssetImportDigestTest] 결과 목록의 어느 파일(옆 폴더의 `side.txt`)을 지워도 다음 대조가 어긋남을 보고 되살린다. 결과 해시는 임포터가 덮어쓰지 않는 목록 하나에서 나온다
 * @details 음성 대조: 결과 해시가 결과 파일 하나만 보던 때 `side.txt` 를 지워도 스탬프가 맞아 다시 임포트하지 않았다(아틀라스 · 립싱크 · 높이장이 저마다 해시를 덮어써야 했다).
 */
SW_TEST_CASE( AssetImportDigestTest, MissingListedOutputIsStale )
{
    const DerivedDataCache  cache = DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
        DerivedDataLayer{ test::TestRunner::makeScratchPath( "ImportDDCMissingSide" ), DerivedDataAccess::ReadWrite }
    } );
    const AbsolutePath      root  = makeCheckout( "ImportMissingSide" );
    const FakeThingImporter importer;
    SW_REQUIRE_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache ) ) );
    SW_REQUIRE_TRUE( FileUtil::removeFile( makeOutputPath( root, "game/pack/things/a/side.txt" ) ).has_value() );

    SW_EXPECT_FALSE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::CheckOnly, nullptr, cache ) ) );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache ) ) );
    SW_EXPECT_TRUE( FileUtil::exists( makeOutputPath( root, "game/pack/things/a/side.txt" ) ) );
    SW_EXPECT_EQUAL( 1u, importer.getImportCount() ); // DDC 에서 되살렸다
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::CheckOnly, nullptr, cache ) ) );
    SW_EXPECT_TRUE( FileUtil::removeFolder( root.getParent() ).has_value() );
}

/**
 * @brief [AssetImportDigestTest] 목록 밖 산출물(`hasAllOutputs` — 모델이 꺼낸 이미지 원본의 자리)이 없으면 결과가 없는 것이라, DDC 로 되살린 뒤에도 실제로 임포트해 채운다
 */
SW_TEST_CASE( AssetImportDigestTest, MissingUnlistedOutputImportsAgain )
{
    /** @brief 결과 곁에 목록에 넣지 않는 `<y>.unlisted` 를 함께 쓰는 임포터입니다. */
    class UnlistedOutputImporter final : public FakeThingImporter
    {
    public:
        bool hasAllOutputs( const AbsolutePath& importedPath ) const override { return FileUtil::isRegularFile( importedPath.removeExtension().appendSuffix( ".unlisted" ) ); }
        bool importSource( const AbsolutePath& sourcePath, const AbsolutePath& importedPath, string_view assetPath ) const override
        {
            return FakeThingImporter::importSource( sourcePath, importedPath, assetPath ) && writeText( importedPath.removeExtension().appendSuffix( ".unlisted" ), "unlisted" );
        }
    };
    const DerivedDataCache       cache = DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
        DerivedDataLayer{ test::TestRunner::makeScratchPath( "ImportDDCUnlisted" ), DerivedDataAccess::ReadWrite }
    } );
    const AbsolutePath           root  = makeCheckout( "ImportMissingUnlisted" );
    const UnlistedOutputImporter importer;
    SW_REQUIRE_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache ) ) );
    SW_REQUIRE_TRUE( FileUtil::removeFile( makeOutputPath( root, "game/pack/things/a.unlisted" ) ).has_value() );

    SW_EXPECT_FALSE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::CheckOnly, nullptr, cache ) ) );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache ) ) );
    SW_EXPECT_EQUAL( 2u, importer.getImportCount() ); // DDC 항목에는 목록 밖 파일이 없다 — 풀고도 결과가 서지 않아 임포터를 불렀다
    SW_EXPECT_TRUE( FileUtil::exists( makeOutputPath( root, "game/pack/things/a.unlisted" ) ) );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::CheckOnly, nullptr, cache ) ) );
    SW_EXPECT_TRUE( FileUtil::removeFolder( root.getParent() ).has_value() );
}

/**
 * @brief [AssetImportDigestTest] 바이트가 같은 두 원본은 한 DDC 항목을 받아도 결과가 각자 제 이름으로 쓰인다
 * @details 키가 내용뿐인 종류(텍스처)에서 항목이 앞 원본의 파일 이름을 들고 있어, 뒤 원본의 결과가 앞 원본 이름으로 쓰이고 제 결과는 없었다(xbox_stick_l.png 가 playstation_stick_l.dds 로).
 */
SW_TEST_CASE( AssetImportDigestTest, SameBytesUnderTwoNamesKeepTheirOwnNames )
{
    const DerivedDataCache  cache     = DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
        DerivedDataLayer{ test::TestRunner::makeScratchPath( "ImportDDC" ), DerivedDataAccess::ReadWrite }
    } );
    const AbsolutePath      firstRoot = makeCheckout( "ImportCacheSameBytesFirst" );
    const FakeThingImporter first;
    SW_REQUIRE_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( firstRoot, first, WriteMode::Apply, nullptr, cache ) ) );

    const AbsolutePath secondRoot = makeContentRoot( "ImportCacheSameBytesSecond" );
    SW_REQUIRE_TRUE( writeText( makeSourcePath( secondRoot, "game/pack/things/twin.src" ), "a" ) ); // a.src 와 같은 바이트, 다른 이름
    const FakeThingImporter  second;
    const AssetImportSummary summary = AssetImportPipelineTestAccess::importAll( secondRoot, second, WriteMode::Apply, nullptr, cache );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( summary ) );
    SW_EXPECT_EQUAL( 0u, second.getImportCount() ); // DDC 에서 받았다
    SW_EXPECT_TRUE( FileUtil::exists( makeOutputPath( secondRoot, "game/pack/things/twin.out" ) ) );
    SW_EXPECT_TRUE( FileUtil::exists( makeOutputPath( secondRoot, "game/pack/things/twin/side.txt" ) ) );
    SW_EXPECT_FALSE( FileUtil::exists( makeOutputPath( secondRoot, "game/pack/things/a.out" ) ) );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( secondRoot, second, WriteMode::CheckOnly, nullptr, cache ) ) );

    SW_EXPECT_TRUE( FileUtil::removeFolder( firstRoot.getParent() ).has_value() );
    SW_EXPECT_TRUE( FileUtil::removeFolder( secondRoot.getParent() ).has_value() );
}

/**
 * @brief [AssetImportDigestTest] 임포트하는 동안 원본이 바뀌면 그 결과를 스탬프 · DDC 에 앞 원본의 것으로 남기지 않고, 다음 임포트가 다시 만든다
 */
SW_TEST_CASE( AssetImportDigestTest, SourceChangedWhileImportingIsNotRecorded )
{
    const DerivedDataCache     cache = DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
        DerivedDataLayer{ test::TestRunner::makeScratchPath( "ImportDDC" ), DerivedDataAccess::ReadWrite }
    } );
    const AbsolutePath         root  = makeCheckout( "ImportSourceChanged" );
    const EditedSourceImporter edited;
    SW_EXPECT_FALSE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, edited, WriteMode::Apply, nullptr, cache ) ) );

    // 원본을 처음 내용으로 되돌린 다른 체크아웃은 DDC 에서 바뀐 원본의 결과를 받지 않는다.
    const FakeThingImporter clean;
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( makeCheckout( "ImportSourceChangedClean" ), clean, WriteMode::Apply, nullptr, cache ) ) );
    SW_EXPECT_EQUAL( 1u, clean.getImportCount() );

    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, edited, WriteMode::Apply, nullptr, cache ) ) );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, edited, WriteMode::CheckOnly, nullptr, cache ) ) );
}

/**
 * @brief [AssetImportDigestTest] 확장자만 다른 두 원본이 한 결과에 쓰면 뒤의 원본을 문제로 알리고(대조 · 임포트 모두) 앞의 원본만 임포트한다
 */
SW_TEST_CASE( AssetImportDigestTest, SourcesWritingOneResultAreReported )
{
    const DerivedDataCache cache = DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
        DerivedDataLayer{ test::TestRunner::makeScratchPath( "ImportDDC" ), DerivedDataAccess::ReadWrite }
    } );
    const AbsolutePath     root  = makeCheckout( "ImportCollision" );
    SW_REQUIRE_TRUE( writeText( makeSourcePath( root, "game/pack/things/a.alt" ), "alt" ) );
    const FakeThingImporter  importer;
    const AssetImportSummary imported = AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), imported._listProblem.size() );
    SW_EXPECT_TRUE( imported._listProblem[0].find( "raw/game/pack/things/a.src" ) != string::npos );
    SW_EXPECT_EQUAL( 1u, importer.getImportCount() );
    // 다시 돌아도 앞 원본을 서로 덮어 다시 임포트하지 않는다.
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache )._listProblem.size() );
    SW_EXPECT_EQUAL( 1u, importer.getImportCount() );
    // 앞 원본을 지우면 결과는 남은 원본의 것이다 — 사라진 원본의 결과로 지우지 않는다.
    SW_REQUIRE_TRUE( FileUtil::removeFile( makeSourcePath( root, "game/pack/things/a.alt" ) ).has_value() );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache ) ) );
    SW_EXPECT_TRUE( FileUtil::exists( makeOutputPath( root, "game/pack/things/a.out" ) ) );
    SW_REQUIRE_TRUE( writeText( makeSourcePath( root, "game/pack/things/a.alt" ), "alt" ) );
    // 범위를 정한 임포트(핫 리로드)도 범위 밖 원본의 결과를 덮지 않는다.
    SW_EXPECT_EQUAL( static_cast<size_t>( 1 ), AssetImportPipelineTestAccess::importSources( root, importer, vector<string>{ "raw/game/pack/things/a.src" }, nullptr, cache )._listProblem.size() );
    SW_EXPECT_EQUAL( 2u, importer.getImportCount() ); // 앞에서 a.src 를 한 번 더 임포트했다
}

/**
 * @brief [AssetImportDigestTest] 규칙(설정)이 다르면 같은 원본이라도 DDC 미스라 임포터가 불린다
 */
SW_TEST_CASE( AssetImportDigestTest, DifferentSettingsMiss )
{
    const DerivedDataCache  cache = DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
        DerivedDataLayer{ test::TestRunner::makeScratchPath( "ImportDDC" ), DerivedDataAccess::ReadWrite }
    } );
    const FakeThingImporter first( "fast" );
    SW_REQUIRE_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( makeCheckout( "ImportSettingsFirst" ), first, WriteMode::Apply, nullptr, cache ) ) );

    const AbsolutePath      secondRoot = makeCheckout( "ImportSettingsSecond" );
    const FakeThingImporter second( "best" );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( secondRoot, second, WriteMode::Apply, nullptr, cache ) ) );
    SW_EXPECT_EQUAL( 1u, second.getImportCount() );
    string text;
    SW_EXPECT_TRUE( FileUtil::readTextFile( makeOutputPath( secondRoot, "game/pack/things/a.out" ), text ).has_value() && text == "out:best" );
}

/**
 * @brief [AssetImportDigestTest] 파일 해시는 바이트의 FNV-1a 64 그대로이고(스탬프 · DDC 열쇠가 바뀌지 않는다), 같은 크기로 다시 써도 새 내용을 따르며 없거나 빈 파일은 0 이다
 */
SW_TEST_CASE( AssetImportDigestTest, FileHashFollowsTheContent )
{
    const AbsolutePath path = test::TestRunner::makeScratchPath( "ImportFileHash.src" );
    SW_EXPECT_EQUAL( uint64{ 0 }, AssetImportPipeline::computeFileHash( path ).value() );
    for ( const string_view text : { string_view{ "one" }, string_view{ "two" } } )
    {
        SW_REQUIRE_TRUE( writeText( path, text ) );
        SW_EXPECT_EQUAL( Hash::compute( text.data(), text.size(), TextCase::Exact ), AssetImportPipeline::computeFileHash( path ).value() );
        SW_EXPECT_EQUAL( Hash::compute( text.data(), text.size(), TextCase::Exact ), AssetImportPipeline::computeFileHash( path ).value() );
    }
    SW_REQUIRE_TRUE( writeText( path, "" ) );
    SW_EXPECT_EQUAL( uint64{ 0 }, AssetImportPipeline::computeFileHash( path ).value() );
}

/**
 * @brief [AssetImportDigestTest] 워커의 `.meta` 고쳐 쓰기는 바탕 글이 그대로일 때만 쓴다 — 그 사이 에디터가 쓴 임포트 설정 · 이름 바꾸기를 덮어 잃지 않는다
 */
SW_TEST_CASE( AssetImportDigestTest, MetaRewriteKeepsAConcurrentEdit )
{
    const AbsolutePath path = test::TestRunner::makeScratchPath( "crate.fbx.meta" );
    SW_REQUIRE_TRUE( writeText( path, "read" ) );
    SW_EXPECT_TRUE( AssetImportPipeline::replaceMetaText( path, "read", "outputs" ) == AssetWriteResult::Written );

    SW_REQUIRE_TRUE( writeText( path, "edited in the editor" ) ); // 워커가 읽은 뒤 에디터가 쓴 서술
    SW_EXPECT_TRUE( AssetImportPipeline::replaceMetaText( path, "outputs", "outputs again" ) == AssetWriteResult::Refused );
    string text;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( path, text ).has_value() );
    SW_EXPECT_TRUE( text == "edited in the editor" );
    SW_EXPECT_TRUE( AssetImportPipeline::replaceMetaText( test::TestRunner::makeScratchPath( "gone.meta" ), "read", "x" ) == AssetWriteResult::Refused );
}

/**
 * @brief [AssetImportDigestTest] 다른 원본의 결과를 읽는 원본은 다른 원본 폴더의 것까지 모두 끝난 뒤에 임포트하고, 나머지는 큰 원본부터 임포트한다
 */
SW_TEST_CASE( AssetImportDigestTest, DependentSourcesRunAfterEveryFolder )
{
    const DerivedDataCache cache = DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
        DerivedDataLayer{ test::TestRunner::makeScratchPath( "ImportDDC" ), DerivedDataAccess::ReadWrite }
    } );
    const AbsolutePath     root  = makeContentRoot( "ImportDependents" );
    SW_REQUIRE_TRUE( writeText( makeSourcePath( root, "game/a/things/needs_body.src" ), "the biggest source of all the sources" ) );
    SW_REQUIRE_TRUE( writeText( makeSourcePath( root, "game/a/things/small.src" ), "s" ) );
    SW_REQUIRE_TRUE( writeText( makeSourcePath( root, "game/b/things/big.src" ), "a big source" ) );
    const OrderedThingImporter importer;
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache ) ) );
    SW_EXPECT_TRUE( ( importer.getOrder() == vector<string>{ "big.src", "small.src", "needs_body.src" } ) );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::CheckOnly, nullptr, cache ) ) );
}

/**
 * @brief [AssetImportDigestTest] 도는 동안 다른 실행이 같은 원본 폴더의 스탬프에 적은 줄을 지우지 않는다
 */
SW_TEST_CASE( AssetImportDigestTest, OverlappingRunsKeepEachOthersStampLines )
{
    const DerivedDataCache cache = DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
        DerivedDataLayer{ test::TestRunner::makeScratchPath( "ImportDDC" ), DerivedDataAccess::ReadWrite }
    } );
    const AbsolutePath     root  = makeCheckout( "ImportOverlap" );
    SW_REQUIRE_TRUE( writeText( makeSourcePath( root, "game/pack/things/b.src" ), "b" ) );
    const OverlappingImporter importer( root, cache );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importSources( root, importer, vector<string>{ "raw/game/pack/things/a.src" }, nullptr, cache ) ) );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::CheckOnly, nullptr, cache ) ) );
}

/**
 * @brief [AssetImportDigestTest] 취소한 임포트는 남은 원본을 건너뛰었다고 알리고 그 스탬프 줄을 건드리지 않는다
 */
SW_TEST_CASE( AssetImportDigestTest, CanceledImportSkipsAndKeepsStampLines )
{
    const DerivedDataCache  cache = DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
        DerivedDataLayer{ test::TestRunner::makeScratchPath( "ImportDDC" ), DerivedDataAccess::ReadWrite }
    } );
    const AbsolutePath      root  = makeCheckout( "ImportCancel" );
    const FakeThingImporter importer;
    SW_REQUIRE_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache ) ) );

    StopSource         cancel;
    AssetImportControl control;
    control._cancel = cancel.getToken();
    cancel.requestStop();
    const vector<string>     listPath{ "raw/game/pack/things/a.src" };
    const AssetImportSummary summary = AssetImportPipelineTestAccess::importSources( root, importer, listPath, nullptr, cache, &control );
    SW_EXPECT_TRUE( summary._listSkippedPath == listPath );
    SW_EXPECT_EQUAL( 0u, summary._importedCount );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::CheckOnly, nullptr, cache ) ) );
}

/**
 * @brief [AssetImportDigestTest] 원본이 해시에 섞은 입력은 스탬프에 기록되고, 그 기록으로 지은 역참조가 입력 하나만 바뀌었을 때 그 원본만 가리킨다
 * @details 관계없는 파일(다른 원본 · 원본 자신)은 가리키는 원본이 없다. 원본을 지우고 다시 임포트하면 그 기록도 역참조에서 빠진다. 입력만 바꾸면 대조가 어긋남으로 잡는다.
 */
SW_TEST_CASE( AssetImportDigestTest, RecordedInputsPointBackToTheirSource )
{
    const DerivedDataCache cache = DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
        DerivedDataLayer{ test::TestRunner::makeScratchPath( "ImportDDC" ), DerivedDataAccess::ReadWrite }
    } );
    const AbsolutePath     root  = makeCheckout( "ImportInputIndex" );
    SW_REQUIRE_TRUE( writeText( makeSourcePath( root, "game/pack/things/b.src" ), "b" ) );
    SW_REQUIRE_TRUE( writeText( makeSourcePath( root, "game/pack/things/a.extra" ), "extra one" ) );
    const FakeThingImporter importer;
    SW_REQUIRE_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache ) ) );

    const AbsolutePath    digestPath = makeOutputPath( root, "game/pack/things/import.stamp" ); // 장부는 콘텐츠의 산출물 곁에 있고 원본 폴더 id 줄을 든다
    AssetImportInputIndex index;
    index.refreshRecord( digestPath );
    vector<string> listSource;
    index.findDependents( "raw/game/pack/things/a.extra", listSource );
    SW_EXPECT_TRUE( ( listSource == vector<string>{ "raw/game/pack/things/a.src" } ) );
    listSource.clear();
    index.findDependents( "raw/game/pack/things/b.src", listSource ); // 원본 자신 · 관계없는 파일은 가리키는 원본이 없다
    index.findDependents( "raw/game/pack/things/other.txt", listSource );
    SW_EXPECT_TRUE( listSource.empty() );

    // 입력만 바꾸면 그 원본만 어긋난다
    SW_REQUIRE_TRUE( writeText( makeSourcePath( root, "game/pack/things/a.extra" ), "extra two" ) );
    const AssetImportSummary drift = AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::CheckOnly, nullptr, cache );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), drift._listProblem.size() );
    SW_EXPECT_TRUE( drift._listProblem[0].find( "raw/game/pack/things/a.src" ) != string::npos );

    // 원본을 지우면 다시 읽은 기록에서 빠진다
    SW_REQUIRE_TRUE( FileUtil::removeFile( makeSourcePath( root, "game/pack/things/a.src" ) ).has_value() );
    SW_REQUIRE_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache ) ) );
    index.refreshRecord( digestPath );
    index.findDependents( "raw/game/pack/things/a.extra", listSource );
    SW_EXPECT_TRUE( listSource.empty() );

    SW_EXPECT_TRUE( FileUtil::removeFolder( root.getParent() ).has_value() );
}

/**
 * @brief [AssetImportDigestTest] 다른 에셋 입력은 GUID 참조로 기록되고, 그 에셋이 바뀌면 그 원본이 대상에 오르며, 그 에셋을 옮겨도 역참조가 이어진다
 * @details 프로세스 색인(`AssetIndex`)을 이 테스트의 표로 잠시 바꿔 정체성 하나를 적는다. 옮기기는 에디터의 옮기기가 부르는 `AssetIndex::move` 다.
 */
SW_TEST_CASE( AssetImportDigestTest, AssetInputsAreRecordedByIdentity )
{
    const test::ScopedAssetIndex scopedIndex( AssetIndex{} );
    const AssetGUID              bodyGUID = AssetGUID::create();
    AssetIndex::record( bodyGUID, "game/pack/bodies/body.mesh" );
    const string bodyReference = AssetIndex::makeReferenceText( bodyGUID );

    AssetImportInputList list;
    list.addAsset( "game/pack/bodies/body.mesh" );
    SW_EXPECT_TRUE( ( list._listAssetID == vector<string>{ bodyReference } ) );

    const DerivedDataCache   cache = DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
        DerivedDataLayer{ test::TestRunner::makeScratchPath( "ImportDDC" ), DerivedDataAccess::ReadWrite }
    } );
    const AbsolutePath       root  = makeCheckout( "ImportAssetInput" );
    const AssetInputImporter importer( "game/pack/bodies/body.mesh" );
    SW_REQUIRE_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache ) ) );
    string digestText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( makeOutputPath( root, "game/pack/things/import.stamp" ), digestText ).has_value() );
    SW_EXPECT_TRUE( digestText.find( bodyReference ) != string::npos );
    SW_EXPECT_TRUE( digestText.find( "< raw/game/pack/things" ) != string::npos ); // 원본 폴더 줄(머리 줄 바로 아래)

    AssetImportInputIndex index;
    index.refreshRecord( makeOutputPath( root, "game/pack/things/import.stamp" ) );
    vector<string> listSource;
    index.findDependents( "game/pack/bodies/body.mesh", listSource ); // 바뀐 몸 메시 → 그것을 읽는 원본
    SW_EXPECT_TRUE( ( listSource == vector<string>{ "raw/game/pack/things/a.src" } ) );

    SW_REQUIRE_TRUE( AssetIndex::move( "game/pack/bodies/body.mesh", "game/pack/moved/body.mesh" ) );
    listSource.clear();
    index.findDependents( "game/pack/moved/body.mesh", listSource ); // 옮긴 자리에서도 같은 GUID 다
    SW_EXPECT_TRUE( ( listSource == vector<string>{ "raw/game/pack/things/a.src" } ) );

    SW_EXPECT_TRUE( FileUtil::removeFolder( root.getParent() ).has_value() );
}

/**
 * @brief [AssetImportDigestTest] 원본 해시를 만들지 못한 원본(0)은 임포트하지 않고 문제로 알린다 — 해시 0 을 스탬프에 남기지 않는다
 */
SW_TEST_CASE( AssetImportDigestTest, SourceWithoutHashIsAProblem )
{
    /** @brief 해시를 늘 만들지 못하는 임포터입니다(규칙 · 입력을 못 읽은 원본의 자리). */
    class HashFailingImporter final : public FakeThingImporter
    {
    public:
        uint64 computeSourceHash( const AbsolutePath& /*sourcePath*/, string_view /*assetPath*/, AssetImportInputList& /*outInput*/ ) const override { return 0; }
    };
    const DerivedDataCache    cache = DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
        DerivedDataLayer{ test::TestRunner::makeScratchPath( "ImportDDC" ), DerivedDataAccess::ReadWrite }
    } );
    const AbsolutePath        root  = makeCheckout( "ImportHashFailing" );
    const HashFailingImporter importer;
    const AssetImportSummary  summary = AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), summary._listProblem.size() );
    SW_EXPECT_TRUE( summary._listProblem[0].find( "raw/game/pack/things/a.src" ) != string::npos );
    SW_EXPECT_EQUAL( 0u, importer.getImportCount() );
    SW_EXPECT_FALSE( FileUtil::exists( makeOutputPath( root, "game/pack/things/a.out" ) ) );

    SW_EXPECT_TRUE( FileUtil::removeFolder( root.getParent() ).has_value() );
}

/**
 * @brief [AssetImportDigestTest] 임포트(Apply · 범위 임포트)는 원본 `.meta` 를 그대로 두고 산출물 표를 대기 줄로 돌려주고, `writePendingMeta` 가 표를 채운다
 * @details 쓰기 전에는 대조(CheckOnly)가 모자란 표를 알린다. 자동 실행도 같은 길로 쓴다(산출물과 표를 함께 커밋한다).
 */
SW_TEST_CASE( AssetImportDigestTest, ApplyLeavesOutputTablePending )
{
    const DerivedDataCache cache      = DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
        DerivedDataLayer{ test::TestRunner::makeScratchPath( "ImportDDC" ), DerivedDataAccess::ReadWrite }
    } );
    const AbsolutePath     root       = makeContentRoot( "ImportOutputTable" );
    const AbsolutePath     sourcePath = makeSourcePath( root, "game/pack/textures/a.png" );
    const AbsolutePath     metaPath   = AssetMeta::makePath( sourcePath );
    const AssetGUID        sourceGUID = AssetGUID::create();
    const string           metaBefore = AssetMetaTestAccess::makeText( "a.png", sourceGUID );
    SW_REQUIRE_TRUE( writeText( sourcePath, "a" ) );
    SW_REQUIRE_TRUE( writeText( metaPath, metaBefore ) );
    const TextureFolderImporter importer;

    AssetImportSummary summary = AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache );
    SW_REQUIRE_TRUE( AssetImportSummaryTestAccess::isClean( summary ) );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), summary._listPendingMeta.size() );
    string metaText;
    SW_REQUIRE_TRUE( FileUtil::readTextFile( metaPath, metaText ).has_value() );
    SW_EXPECT_TRUE( metaText == metaBefore );
    SW_EXPECT_FALSE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::CheckOnly, nullptr, cache ) ) );

    // 범위 임포트(핫 리로드 · 콘솔 명령의 길)도 같은 대기 줄을 지난다
    const vector<string> listScope{ "raw/game/pack/textures/a.png" };
    summary = AssetImportPipelineTestAccess::importSources( root, importer, listScope, nullptr, cache );
    SW_REQUIRE_EQUAL( static_cast<size_t>( 1 ), summary._listPendingMeta.size() );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( metaPath, metaText ).has_value() );
    SW_EXPECT_TRUE( metaText == metaBefore );

    summary.writePendingMeta();
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( summary ) );
    SW_EXPECT_TRUE( summary._listPendingMeta.empty() );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( metaPath, metaText ).has_value() );
    AssetMeta meta;
    SW_REQUIRE_TRUE( meta.parseXML( metaText, "raw/game/pack/textures/a.png.meta" ).has_value() );
    SW_EXPECT_TRUE( ( meta._listOutput == vector<AssetImportOutput>{
                                              AssetImportOutput{ ".dds", AssetGUID::fromName( sourceGUID, ".dds" ).toString() }
    } ) );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::CheckOnly, nullptr, cache ) ) );

    SW_EXPECT_TRUE( FileUtil::removeFolder( root.getParent() ).has_value() );
}

/**
 * @brief [AssetImportDigestTest] 형식 변형처럼 결과에 정체성이 없는 임포터는 같은 원본의 산출물 표를 고치지 않는다
 * @details 예전에는 변형 임포트가 `.dds` 줄을 지우고 제 줄을 적어, 두 번째 묶음부터 "임포트하는 동안 바뀌었다" 로 졌다(웹 · Android 쿠킹).
 */
SW_TEST_CASE( AssetImportDigestTest, VariantImportLeavesTheOutputTable )
{
    const DerivedDataCache cache      = DerivedDataCacheTestAccess::make( vector<DerivedDataLayer>{
        DerivedDataLayer{ test::TestRunner::makeScratchPath( "ImportDDC" ), DerivedDataAccess::ReadWrite }
    } );
    const AbsolutePath     root       = makeContentRoot( "ImportVariantTable" );
    const AbsolutePath     sourcePath = makeSourcePath( root, "game/pack/textures/a.png" );
    SW_REQUIRE_TRUE( writeText( sourcePath, "a" ) );
    SW_REQUIRE_TRUE( writeText( AssetMeta::makePath( sourcePath ), AssetMetaTestAccess::makeText( "a.png", AssetGUID::create() ) ) );
    const TextureFolderImporter importer;
    AssetImportSummary          summary = AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::Apply, nullptr, cache );
    summary.writePendingMeta();
    SW_REQUIRE_TRUE( AssetImportSummaryTestAccess::isClean( summary ) );

    const TextureVariantFolderImporter variantImporter;
    summary = AssetImportPipelineTestAccess::importAll( root, variantImporter, WriteMode::Apply, nullptr, cache );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( summary ) );
    SW_EXPECT_TRUE( summary._listPendingMeta.empty() );
    SW_EXPECT_TRUE( FileUtil::exists( makeOutputPath( root, "game/pack/textures/a.astc.dds" ) ) );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, variantImporter, WriteMode::CheckOnly, nullptr, cache ) ) );
    SW_EXPECT_TRUE( AssetImportSummaryTestAccess::isClean( AssetImportPipelineTestAccess::importAll( root, importer, WriteMode::CheckOnly, nullptr, cache ) ) );

    SW_EXPECT_TRUE( FileUtil::removeFolder( root.getParent() ).has_value() );
}

/**
 * @brief 정체성 규칙의 음성 줄 확장자는 공통 디코더가 읽는 소리 접미사(정본)와 같은 집합이어야 한다. 프로젝트 규칙이 어긋나면 여기서 진다.
 */
SW_TEST_CASE( AssetImportDigestTest, VoiceRuleExtensionsMatchTheDecodableSoundSuffixes )
{
    SW_EXPECT_TRUE( LipSyncImporter::hasDecodableVoiceExtensions( engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>().getIdentityRules() ) );
    AssetIdentityRules rules;
    rules._listImportedFolder = {
        AssetImportedFolder{ "voice", { ".ogg", ".wav" }, { ".visemes.xml" }, false, true }
    };
    SW_EXPECT_TRUE( LipSyncImporter::hasDecodableVoiceExtensions( rules ) );
    rules._listImportedFolder[0]._listSourceExtension = { ".wav" }; // 디코더가 읽는 .ogg 를 빠뜨렸다
    SW_EXPECT_FALSE( LipSyncImporter::hasDecodableVoiceExtensions( rules ) );
    rules._listImportedFolder[0]._listSourceExtension = { ".wav", ".mp3" }; // 공통 디코더가 읽지 못하는 형식
    SW_EXPECT_FALSE( LipSyncImporter::hasDecodableVoiceExtensions( rules ) );
}

SW_TEST_FILE_END()
