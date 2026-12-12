#include "pch.h"

#include "Editor/Common/Asset/LipSyncImporter.h"

#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/Task/TaskSubsystem.h"

#include "Editor/Common/Asset/AssetImportDigestUtil.h"
#include "Editor/Common/Asset/AssetSourceLocator.h"
#include "Editor/Common/Workspace/EditorSubsystems.h"

#include "Engine/Animation/Facial/VisemeTrack.h"
#include "Engine/Asset/Cache/SharedAssetRef.h"
#include "Engine/Asset/Cook/CookRecord.h"
#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/CookCodeDigest.h"
#include "Engine/Presentation/AudioPlayableAsset.h"
#include "Engine/Presentation/IVoiceDecoder.h"
#include "Engine/Serialization/Reference/AssetDatabase.h"

namespace sw::editor
{
    namespace
    {
        struct LipSyncImporterInternal
        {
            static constexpr string_view kImportDigestHeader = "SWLIPSYNCIMPORT 0";
            /** @brief 분석기(`VisemeTrack::analyze`)나 트랙 형식을 바꿔 같은 음성에서 다른 트랙이 나오면 올립니다. 모든 스탬프가 어긋나 한 번 다시 임포트합니다. */
            static constexpr uint32 kAnalyzerVersion = 0;
        };

        /** @brief 임포트 한 번에 부른 스레드가 한 번 찾아 임포터에 넘기는 입력입니다(분석 표 · 디코더). */
        struct LipSyncImportInputs
        {
            string                            _tablePath;
            shared_ptr<const LipSyncSettings> _pTable;
            uint64                            _tableHash{ 0 };
            IVoiceDecoder*                    _pDecoder{ nullptr };

            /**
             * @brief 분석 표와 디코더를 찾습니다. 다 찾으면 빈 글이고, 못 찾으면 까닭 한 줄입니다.
             * @details 핫 리로드 워커에서도 부르므로 에디터 서비스를 찾지 않는다. 표 경로는 엔진 기본 에셋 파일을 직접 읽는다(`EngineDefaultAssets::load`).
             */
            [[nodiscard]] string find()
            {
                if ( LipSyncImporter::hasDecodableVoiceExtensions( AssetIdentityRules::getProjectRules() ) == false )
                {
                    StringBuilder<constant::buffer::kMax512> problemBuilder;
                    problemBuilder.appendFormat( "%# 의 '%#' 줄 원본 확장자가 공통 디코더가 읽는 소리 접미사(AudioClipAssetKind)와 다릅니다 - 비즘 트랙을 임포트하지 않습니다", AssetIdentityRules::kConfigFile,
                                                 VisemeTrack::kVoiceFolder );
                    return string( problemBuilder.view() );
                }
                _pDecoder = IVoiceDecoder::find();
                if ( _pDecoder == nullptr )
                    return "Lip sync import needs the audio decoder - this build has no audio (the client build imports)";
                const unique_ptr<EngineDefaultAssets> pDefaults = EngineDefaultAssets::load();
                if ( pDefaults == nullptr )
                    return "Lip sync import could not read the engine default assets - no viseme track is imported";
                // 분석 표는 런타임 얼굴과 같은 공유 캐시의 한 벌이다.
                _tablePath = pDefaults->_lipSyncSettings.get();
                _pTable    = SharedAssetCache<LipSyncSettings>::acquire( _tablePath ).snapshot();
                string tableText;
                if ( _pTable == nullptr || AssetIO::readTextAsset( AssetID{ _tablePath }, tableText ) == false )
                {
                    StringBuilder<constant::buffer::kMax512> problemBuilder;
                    problemBuilder.appendFormat( "Lip sync settings '%#' could not be read - no viseme track is imported", _tablePath );
                    return string( problemBuilder.view() );
                }
                _tableHash = Hash::compute( tableText, TextCase::Exact );
                return {};
            }
        };

        /**
         * @class LipSyncRawImporter
         * @brief 음성 원본이 일괄 임포트에 답하는 것들입니다. 분석 표 · 디코더는 만든 쪽(호출 스레드)이 찾아 넘긴다 — 워커는 서비스를 찾지 않는다.
         */
        class LipSyncRawImporter final : public IRawAssetImporter
        {
        public:
            LipSyncRawImporter( const LipSyncSettings& table, string tablePath, uint64 tableHash, IVoiceDecoder& decoder )
                : _table{ table }
                , _tablePath{ std::move( tablePath ) }
                , _tableHash{ tableHash }
                , _decoder{ decoder }
            {
            }

            string_view  getSourceFolderName() const override { return VisemeTrack::kVoiceFolder; }
            string_view  getDigestHeader() const override { return LipSyncImporterInternal::kImportDigestHeader; }
            string_view  getImportedLabel() const override { return "viseme track"; }
            uint64       findCodeDigest() const override { return CookCodeDigest::find( "LipSyncImport" ); }
            bool         isSourceFile( string_view path ) const override { return AssetIdentityRules::getProjectRules().isImportSource( VisemeTrack::kVoiceFolder, path ); }
            AbsolutePath makeImportedPath( const AbsolutePath& contentRoot, const AbsolutePath& sourcePath ) const override
            {
                // 런타임이 트랙을 찾는 곁 파일 규칙과 같은 함수로 자리를 짓는다(둘이 갈리면 구운 트랙을 런타임이 못 찾는다).
                const string outputID = VisemeTrack::makePathForAudio( AssetPaths::toContentAssetID( contentRoot, sourcePath.str() ) );
                return outputID.empty() ? AbsolutePath{} : AssetPaths::joinContentPath( contentRoot, outputID );
            }
            uint64 computeSourceHash( const AbsolutePath& sourcePath, string_view assetPath, AssetImportInputList& outInput ) const override
            {
                (void)assetPath;
                const uint64 sourceHash = AssetSourceLocator::computeHash( sourcePath );
                if ( sourceHash == 0 )
                    return 0;
                outInput.addAsset( _tablePath ); // 표를 고치면 모든 트랙을 다시 굽는다
                return Hasher{}.add( sourceHash ).add( _tableHash ).add( static_cast<uint64>( LipSyncImporterInternal::kAnalyzerVersion ) ).finish();
            }
            const utf8* findUnsupportedReason( const AbsolutePath& sourcePath ) const override
            {
                (void)sourcePath;
                return nullptr;
            }
            [[nodiscard]] bool importSource( const AbsolutePath& sourcePath, const AbsolutePath& importedPath, string_view assetPath ) const override
            {
                vector<float32> listSample;
                uint32          sampleRate = 0;
                if ( _decoder.decodeMono( AssetID{ assetPath }, listSample, sampleRate ) == false )
                {
                    SW_LOG_ERROR_ID( "LipSyncImporter.DecodeFailed", "Lip sync import could not decode '%#'", sourcePath.c_str() );
                    return false;
                }
                VisemeTrack track;
                VisemeTrack::analyze( listSample, sampleRate, _table, track );
                // 산출물은 문서 저장 입구(`saveToFile`)가 아니라 산출물 쓰기 입구로 쓴다(머리 없음 · DDC 풀기와 같은 길).
                if ( AssetIdentityRules::writeImportOutput( importedPath, track.toXML() ) )
                    return true;
                SW_LOG_ERROR_ID( "LipSyncImporter.WriteFailed", "Lip sync import could not write '%#'", importedPath.c_str() );
                return false;
            }

        private:
            const LipSyncSettings& _table; ///< 분석 표(공유 캐시의 한 벌, 만든 쪽이 쥔다)
            const string           _tablePath;
            const uint64           _tableHash;
            IVoiceDecoder&         _decoder; // 상태가 없어 어느 스레드에서 불러도 된다(`IVoiceDecoder`)
        };
    } // namespace

    AssetImportSummary LipSyncImporter::importAllLipSync( const AssetPaths& assetPaths, WriteMode mode )
    {
        LipSyncImportInputs inputs;
        string              problem = inputs.find();
        if ( problem.empty() == false )
            return AssetImportSummary::makeFailed( std::move( problem ) );
        const LipSyncRawImporter         importer{ *inputs._pTable, inputs._tablePath, inputs._tableHash, *inputs._pDecoder };
        const expected<DerivedDataCache> derivedDataCache = DerivedDataCache::open( DerivedDataBucket::Import );
        if ( derivedDataCache.has_value() == false )
        {
            StringBuilder<constant::buffer::kMax512> problemBuilder;
            problemBuilder.appendFormat( "DDC config: %# (%#)", derivedDataCache.error().message(), derivedDataCache.error().detail() );
            return AssetImportSummary::makeFailed( string( problemBuilder.view() ) );
        }
        return AssetImportDigestUtil::importAll( assetPaths.getRootFolderPath(), importer, mode, editor::findSubsystem<TaskSubsystem>(), *derivedDataCache ); // 선택: 없으면 이 스레드가 직렬로 임포트한다(계약)
    }

    bool LipSyncImporter::isRawVoicePath( string_view path )
    {
        return AssetIdentityRules::getProjectRules().isImportSource( VisemeTrack::kVoiceFolder, path ) && AssetImportDigestUtil::isUnderSourceFolder( path, VisemeTrack::kVoiceFolder );
    }

    bool LipSyncImporter::hasDecodableVoiceExtensions( const AssetIdentityRules& rules )
    {
        uint32 ruleCount     = 0;
        bool   bAllDecodable = true;
        rules.forEachSourceExtension( VisemeTrack::kVoiceFolder, [&ruleCount, &bAllDecodable]( string_view extension )
        {
            ++ruleCount;
            bAllDecodable = bAllDecodable && AudioClipAssetKind::isDecodable( extension );
        } );
        uint32 decodableCount = 0;
        for ( const AssetSuffix& suffix : AudioClipAssetKind::kArrAssetSuffix )
        {
            if ( AudioClipAssetKind::isDecodable( suffix._text ) )
                ++decodableCount;
        }
        // 규칙 줄이 모두 디코더 접미사이고 수가 같으면 같은 집합이다(규칙 줄에 겹친 확장자가 없다).
        return bAllDecodable && ruleCount == decodableCount;
    }

    void LipSyncImporter::importChangedSources( AssetSourceBatch& batch )
    {
        // 바뀐 음성의 트랙만 다시 굽는다. 스탬프를 적는 길은 `importAllLipSync` 와 같은 `AssetImportDigestUtil` 한 곳이다.
        vector<AssetSourceBatchEntry> listEntry;
        for ( size_t itemIndex = 0; itemIndex < batch._listItem.size(); ++itemIndex )
        {
            AssetSourceBatchItem& item = batch._listItem[itemIndex];
            item._bRan                 = true;
            item._bHandled             = isRawVoicePath( item._relativePath );
            if ( item._bHandled )
                listEntry.push_back( AssetSourceBatchEntry{ itemIndex, vector<string>{ item._relativePath } } );
        }
        if ( listEntry.empty() )
            return;
        LipSyncImportInputs inputs;
        const string        problem = inputs.find();
        if ( problem.empty() == false )
        {
            SW_LOG_ERROR_ID( "LipSyncImporter.ChangedVoiceNotImported", "%#", problem.c_str() );
            return;
        }
        const LipSyncRawImporter importer{ *inputs._pTable, inputs._tablePath, inputs._tableHash, *inputs._pDecoder };
        AssetImportDigestUtil::importChangedSources( batch, listEntry, importer );
    }
} // namespace sw::editor
