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
#include "Engine/Asset/AssetDatabase.h"
#include "Engine/Asset/Cache/SharedAssetRef.h"
#include "Engine/Asset/Cook/CookRecord.h"
#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/CookCodeDigest.h"
#include "Engine/Presentation/IVoiceDecoder.h"

namespace sw::editor
{
    namespace
    {
        struct LipSyncImporterInternal
        {
            static constexpr string_view kImportDigestHeader = "SWLIPSYNCIMPORT 1";
            /** @brief 분석기(`VisemeTrack::analyze`)나 트랙 형식을 바꿔 같은 음성에서 다른 트랙이 나오면 올립니다. 모든 스탬프가 어긋나 한 번 다시 임포트합니다. */
            static constexpr uint32 kAnalyzerVersion = 1;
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

            string_view  getRawFolderName() const override { return VisemeTrack::kVoiceFolder; }
            string_view  getDigestHeader() const override { return LipSyncImporterInternal::kImportDigestHeader; }
            string_view  getImportedLabel() const override { return "viseme track"; }
            uint64       findCodeDigest() const override { return CookCodeDigest::find( "LipSyncImport" ); }
            bool         isSourceFile( string_view path ) const override { return AssetIdentityRules::getProjectRules().isImportSource( VisemeTrack::kVoiceFolder, path ); }
            AbsolutePath makeImportedPath( const AbsolutePath& sourcePath ) const override
            {
                return AssetImportDigestUtil::makeImportedPath( sourcePath, VisemeTrack::kVoiceFolder, VisemeTrack::kTrackFolder, VisemeTrack::kExtension );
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

    AssetImportSummary LipSyncImporter::importAllLipSync( const AssetPaths& assetPaths, AssetImportMode mode )
    {
        IVoiceDecoder* const pDecoder = IVoiceDecoder::find();
        if ( pDecoder == nullptr )
            return AssetImportSummary::makeFailed( "Lip sync import needs the audio decoder - this build has no audio (the client build imports)" );
        // 분석 표는 런타임 얼굴과 같은 공유 캐시의 한 벌이다.
        const string                            tablePath = editor::getSubsystem<const EngineDefaultAssets>()._lipSyncSettings.get();
        const shared_ptr<const LipSyncSettings> pTable    = SharedAssetCache<LipSyncSettings>::acquire( tablePath ).snapshot();
        string                                  tableText;
        if ( pTable == nullptr || AssetIO::readTextAsset( AssetID{ tablePath }, tableText ) == false )
        {
            StringBuilder<constant::buffer::kMax512> problemBuilder;
            problemBuilder.appendFormat( "Lip sync settings '%#' could not be read - no viseme track is imported", tablePath );
            return AssetImportSummary::makeFailed( string( problemBuilder.view() ) );
        }
        const uint64                     tableHash = Hash::compute( tableText, TextCase::Exact );
        const LipSyncRawImporter         importer{ *pTable, tablePath, tableHash, *pDecoder };
        const expected<DerivedDataCache> derivedDataCache = DerivedDataCache::open( DerivedDataBucket::Import );
        if ( derivedDataCache.has_value() == false )
        {
            StringBuilder<constant::buffer::kMax512> problemBuilder;
            problemBuilder.appendFormat( "DDC config: %# (%#)", derivedDataCache.error().message(), derivedDataCache.error().detail() );
            return AssetImportSummary::makeFailed( string( problemBuilder.view() ) );
        }
        return AssetImportDigestUtil::importAll( assetPaths.getRootFolderPath(), importer, mode, editor::findSubsystem<TaskSubsystem>(), *derivedDataCache ); // 선택: 없으면 이 스레드가 직렬로 임포트한다(계약)
    }
} // namespace sw::editor
