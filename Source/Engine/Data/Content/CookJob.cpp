#include "pch.h"

#include "Engine/Data/Content/CookJob.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/atomic.h"
#include "Core/Container/EnumArray.h"
#include "Core/File/FileUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Path/PathRules.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/Data/Content/CookCodeDigest.h"

#include "Foundation/Reflection/EnumNameCache.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct CookJobInternal
        {
            inline static thread_local CookJob* t_pCurrent{ nullptr };

            /** @brief 에셋 읽기 입력의 id 입니다(`normalizeAssetID` 로 맞춘다). 루트 밖으로 나가는 id(`..`)는 입력이 될 수 없어 오류를 남기고 false 입니다. */
            [[nodiscard]] static bool tryMakeInputID( const AssetID& id, string& outID )
            {
                outID = AssetPaths::normalizeAssetID( id.view() );
                if ( outID.empty() == false )
                    return true;
                SW_LOG_ERROR_ID( "CookJob.CookInputLeavesContent", "Cook input '%#' leaves the content tree - it cannot be recorded, so the read fails", id.view() );
                return false;
            }

            /**
             * @brief 입력으로 적을 수 있는 디스크 경로면 true 입니다. 빈 경로면 오류를 남기고 false 입니다(파일 머리말).
             * @details `DiskPath` 는 만들 때 `.` · `..` · 끝 구분자를 접은 정규형이라 같은 파일의 입력이 그대로 한 글로 적힌다 — 글로 되돌려 다시 풀지 않는다.
             */
            [[nodiscard]] static bool validateInputDiskPath( const DiskPath& diskPath )
            {
                if ( diskPath.empty() == false )
                    return true;
                SW_LOG_ERROR_ID( "CookJob.CookInputCannotMade", "Cook input '%#' cannot be made absolute - it is not recorded, so the read fails", diskPath.str() );
                return false;
            }

            /** @brief 작업에 내용 입력(에셋 · 디스크 파일) 하나를 기록합니다. */
            static void recordContentInput( CookJob& job, CookInputType type, string source, optional<uint64> contentHash )
            {
                CookInput input;
                input._type        = type;
                input._source      = std::move( source );
                input._contentHash = contentHash;
                job.recordInput( input );
            }

            /** @brief 작업이 없을 때의 읽기 판정입니다(`CookJob::recordReadInput` 참고). */
            [[nodiscard]] static bool allowReadOutsideJob( string_view source )
            {
                const AssetPaths* const pAssetPaths = engine::EngineScopeUtil::findSubsystem<AssetPaths>(); // 엔진 범위 없이 도는 도구 · 테스트는 쿠킹 세션이 없다
                if ( pAssetPaths == nullptr || pAssetPaths->isCookSessionOpen() == false )
                    return true;
                SW_LOG_ERROR_ID( "CookJob.ReadDuringCookingOutside", "'%#' was read during cooking outside a cook job - the read is not recorded as an input, so it fails (open a CookJob around the cooker)",
                                 source );
                return false;
            }

            /**
             * @brief 지금 폴더를 훑은 목록 입력의 해시입니다(기록이 새것인지 볼 때). 폴더가 없으면 없음입니다.
             * @return 순회가 도중에 멈췄으면 오류입니다 — 부분 목록의 해시나 "폴더 없음" 으로 접으면 폴더가 없던 기록과 같아질 수 있다.
             */
            static expected<optional<uint64>> computeListingHash( const AbsolutePath& folderPath, string_view extension )
            {
                if ( FileUtil::isFolder( folderPath ) == false )
                    return optional<uint64>{};
                vector<AbsolutePath> listFile;
                // 도중에 멈춘 목록의 해시는 믿을 수 없다(경로는 `FileUtil::collectFiles` 가 알린다). 부르는 쪽은 오류를 "바뀌었다" 로 다뤄 다시 굽는다.
                if ( FileUtil::collectFiles( folderPath, extension, listFile, ScanDepth::Recursive ) == false )
                    return unexpected( Error{ Error::Type::ExternalFailure, "the cook input folder could not be listed", folderPath.str() } );
                return optional<uint64>{ computeListingHash( folderPath, listFile ) };
            }

            /**
             * @brief 이미 모은 목록 @p listFile(@p folderPath 아래 파일)의 해시입니다 — 폴더 기준 상대 경로를 정렬해 해시한다. 디스크를 보지 않는다.
             * @details `collectFiles` 는 쿠커에 넘긴 그 목록으로 해시한다. 폴더를 다시 훑으면 두 훑기 사이에 생긴 파일 때문에 쿠커가 쓴 목록과 기록이 다른 스냅숏이 된다.
             */
            static uint64 computeListingHash( const AbsolutePath& folderPath, const vector<AbsolutePath>& listFile )
            {
                const string   root{ PathRules::trimTrailingSlashes( PathUtil::normalizeSeparators( folderPath.str() ) ) };
                vector<string> listRelative;
                listRelative.reserve( listFile.size() );
                for ( const AbsolutePath& filePath : listFile )
                {
                    const string normalized = PathUtil::normalizeSeparators( filePath.str() );
                    listRelative.push_back( normalized.size() > root.size() ? string( normalized.substr( root.size() + 1 ) ) : normalized );
                }
                VectorUtil::sort( listRelative );
                string canonical;
                for ( const string& relative : listRelative )
                {
                    canonical.append( relative ).append( "\n" );
                }
                // 빈 목록도 "폴더가 있다" 이므로 0(폴더 없음)과 다르다.
                canonical.append( "listing" );
                return Hash::compute( canonical.c_str(), canonical.size(), TextCase::Exact );
            }
        };
    } // namespace

    CookSession::CookSession( AssetPaths& assetPaths, const AbsolutePath& cookedFolder )
        : _assetPaths{ assetPaths }
        , _bOpen{ assetPaths.openCookSession( cookedFolder ) ? SW_TRUE : SW_FALSE }
    {
    }

    CookSession::~CookSession()
    {
        if ( _bOpen == SW_TRUE )
            _assetPaths.closeCookSession();
    }

    CookJobDesc CookJobDesc::make( const CookerID cooker, const uint64 settingsHash, const string_view target )
    {
        // 셰이더 작업의 지문은 도구 지문이다 — 입력 목록의 지문으로 지으면 DXC 를 바꿔도 키가 그대로다.
        if ( cooker == CookerID::Shader )
            internal::LowLevelReportUtil::reportContractViolation( "CookJobDesc::make got CookerID::Shader - shader jobs use makeShader with the toolchain digest" );
        const uint64 codeDigest = CookCodeDigest::find( cooker );
        // 표에 없으면(입력 목록에 올리지 않음) 만드는 자리에서 멈춘다 — 키를 지을 때 멈추면 어느 쿠커인지 멀다.
        if ( codeDigest == 0 )
            internal::LowLevelReportUtil::reportContractViolation( "CookJobDesc::make got a cooker that Config/Build/CookCodeInputs.json does not list" );
        return CookJobDesc{ cooker, codeDigest, target, settingsHash };
    }

    CookJobDesc CookJobDesc::makeShader( const uint64 toolchainDigest, const string_view target, const uint64 settingsHash )
    {
        if ( toolchainDigest == 0 )
            internal::LowLevelReportUtil::reportContractViolation( "CookJobDesc::makeShader got no toolchain digest" );
        return CookJobDesc{ CookerID::Shader, toolchainDigest, target, settingsHash };
    }

    CookJob::CookJob( CookJobDesc desc )
        : _desc{ std::move( desc ) }
        , _listInput{}
        , _pOuter{ CookJobInternal::t_pCurrent }
    {
        CookJobInternal::t_pCurrent = this;
    }

    CookJob::~CookJob()
    {
        // 사슬이 죽은 작업을 가리키면 뒤의 읽기 기록이 해제된 메모리에 쓴다 — 모든 구성에서 멈춘다.
        if ( CookJobInternal::t_pCurrent != this )
            FatalFormat::reportFatalError( "CookJob destroyed out of order or on another thread - the thread's job chain would point at a dead job" );
        CookJobInternal::t_pCurrent = _pOuter;
    }

    bool CookJob::isInsideJob()
    {
        return CookJobInternal::t_pCurrent != nullptr;
    }

    expected<optional<uint64>> CookInput::computeCurrentHash() const
    {
        const auto toPresent = []( const expected<uint64>& hash ) -> expected<optional<uint64>>
        {
            if ( hash.has_value() == false )
                return unexpected( hash.error() );
            return optional<uint64>{ *hash };
        };
        switch ( _type )
        {
            case CookInputType::Asset:
            {
                const optional<DiskPath> absPath = engine::EngineScopeUtil::getSubsystem<AssetPaths>().findLooseFile( _source ); // 읽기다 — 없는 입력은 해시 없음
                if ( absPath.has_value() == false )
                    return optional<uint64>{};
                return toPresent( ContentHash::computeFile( *absPath ) );
            }
            case CookInputType::DiskFile:
            {
                const AbsolutePath diskFile = FileUtil::toDiskPath( _source );
                if ( FileUtil::isRegularFile( diskFile ) == false )
                    return optional<uint64>{};
                return toPresent( ContentHash::computeFile( diskFile ) );
            }
            case CookInputType::Listing:
            {
                return CookJobInternal::computeListingHash( FileUtil::toDiskPath( _source ), _extension );
            }
            case CookInputType::Count:
            {
                break;
            }
        }
        return unexpected( Error{ Error::Type::InvalidArgument, "unknown cook input type" } );
    }

    void CookInput::write( ByteWriter& writer ) const
    {
        writer.writeUint8( static_cast<uint8>( _type ) );
        writer.writeString( _source );
        writer.writeString( _extension );
        writer.writeUint8( _contentHash.has_value() ? 1 : 0 );
        writer.writeUint64( _contentHash.has_value() ? *_contentHash : 0 );
    }

    bool CookInput::read( ByteReader& reader )
    {
        const uint8 type = reader.readUint8();
        if ( type >= kEnumCount<CookInputType> )
            return false;
        _type                 = static_cast<CookInputType>( type );
        _source               = reader.readString();
        _extension            = reader.readString();
        const uint8  presence = reader.readUint8();
        const uint64 hash     = reader.readUint64();
        if ( presence > 1 )
            return false;
        _contentHash = presence == 1 ? optional<uint64>{ hash } : optional<uint64>{};
        return reader.hasFailed() == false;
    }

    bool CookJob::recordReadInput( const AssetID& id, const uint8* pData, size_t size )
    {
        CookJob* pJob = CookJobInternal::t_pCurrent;
        if ( pJob == nullptr )
            return CookJobInternal::allowReadOutsideJob( id.view() );
        string inputID;
        if ( CookJobInternal::tryMakeInputID( id, inputID ) == false )
            return false;
        CookJobInternal::recordContentInput( *pJob, CookInputType::Asset, std::move( inputID ), ContentHash::computeBytesHash( { pData, size } ) );
        return true;
    }

    bool CookJob::recordDiskReadInput( const DiskPath& diskPath, const uint8* pData, size_t size )
    {
        CookJob* pJob = CookJobInternal::t_pCurrent;
        if ( pJob == nullptr )
            return CookJobInternal::allowReadOutsideJob( diskPath.str() );
        return pJob->recordDiskInput( diskPath, ContentHash::computeBytesHash( { pData, size } ) );
    }

    bool CookJob::needsCallingThreadRead()
    {
        const AssetPaths* const pAssetPaths = engine::EngineScopeUtil::findSubsystem<AssetPaths>(); // 엔진 범위 없이 도는 도구 · 테스트는 쿠킹 세션이 없다
        return CookJobInternal::t_pCurrent != nullptr || ( pAssetPaths != nullptr && pAssetPaths->isCookSessionOpen() );
    }

    bool CookJob::allowAsyncRead( const AssetID& id )
    {
        if ( needsCallingThreadRead() == false )
            return true;
        SW_LOG_ERROR_ID( "CookJob.ReadAsynchronouslyDuringCooking", "'%#' was read asynchronously during cooking - its completion is not recorded as an input; cookers read synchronously", id.view() );
        return false;
    }

    void CookJob::recordMissingRead( const AssetID& id )
    {
        CookJob* pJob = CookJobInternal::t_pCurrent;
        string   inputID;
        if ( pJob != nullptr && CookJobInternal::tryMakeInputID( id, inputID ) ) // 루트 밖 id 는 오류 로그로 남는다 — 읽기는 이미 실패다
            CookJobInternal::recordContentInput( *pJob, CookInputType::Asset, std::move( inputID ), nullopt );
    }

    void CookJob::recordMissingDiskRead( const DiskPath& diskPath )
    {
        CookJob* pJob = CookJobInternal::t_pCurrent;
        if ( pJob != nullptr )
            (void)pJob->recordDiskInput( diskPath, nullopt ); // 실패는 오류 로그로 남는다 — 읽기는 이미 실패라 돌려줄 것이 없다
    }

    bool CookJob::collectFiles( const AbsolutePath& folderPath, string_view extension, vector<AbsolutePath>& outListFile )
    {
        outListFile.clear();
        // 폴더가 없으면 빈 목록이 맞다(목록 해시 없음으로 기록된다). 도중에 멈춘 부분 목록은 구울 것을 빠뜨리므로 실패다(`FileUtil::collectFiles` 가 경로를 알린다).
        const bool bFolder = FileUtil::isFolder( folderPath );
        if ( bFolder && FileUtil::collectFiles( folderPath, extension, outListFile, ScanDepth::Recursive ) == false )
            return false;
        VectorUtil::sort( outListFile );
        CookJob* pJob = CookJobInternal::t_pCurrent;
        if ( pJob == nullptr )
            return true;
        CookInput input;
        input._type = CookInputType::Listing;
        // 폴더는 절대 경로로 둔다 — 도메인 폴더(`engine`)는 에셋 id 로 줄이면 다시 풀 때 같은 폴더로 돌아오지 않는다.
        if ( CookJobInternal::validateInputDiskPath( folderPath ) == false )
            return false;
        input._source    = folderPath.str();
        input._extension = string( extension );
        if ( bFolder )
            input._contentHash = CookJobInternal::computeListingHash( folderPath, outListFile );
        pJob->recordInput( input );
        return true;
    }

    optional<CookInput> CookJob::makeDiskInput( const DiskPath& diskPath, optional<uint64> contentHash )
    {
        if ( CookJobInternal::validateInputDiskPath( diskPath ) == false )
            return nullopt;
        // 붙인 도메인 · 콘텐츠 루트 아래면 에셋(id), 밖이면 디스크 파일(절대 경로)이다.
        optional<CookInput> input{ std::in_place };
        input->_source      = engine::EngineScopeUtil::getSubsystem<AssetPaths>().toAssetID( diskPath );
        input->_type        = input->_source.empty() ? CookInputType::DiskFile : CookInputType::Asset;
        input->_source      = input->_source.empty() ? diskPath.str() : input->_source;
        input->_contentHash = contentHash;
        return input;
    }

    bool CookJob::recordDiskInput( const DiskPath& diskPath, optional<uint64> contentHash )
    {
        const optional<CookInput> input = makeDiskInput( diskPath, contentHash );
        if ( input.has_value() )
            recordInput( *input );
        return input.has_value();
    }

    void CookJob::recordInput( const CookInput& input )
    {
        const string sourceKey = input.makeSourceKey(); // 바깥 작업마다 다시 만들지 않는다
        for ( CookJob* pJob = this; pJob != nullptr; pJob = pJob->_pOuter )
        {
            if ( pJob->_uniqueSetKnownSource.insert( sourceKey ).second )
                pJob->_listInput.push_back( input );
        }
    }

    void CookJob::replayInputs( span<const CookInput> listInput )
    {
        CookJob* const pJob = CookJobInternal::t_pCurrent;
        if ( pJob == nullptr )
            return;
        for ( const CookInput& input : listInput )
        {
            pJob->recordInput( input );
        }
    }

    uint64 CookJob::computeKey( const CookJobDesc& desc, const vector<CookInput>& listInput )
    {
        const string canonical = makeKeyDescription( desc, listInput );
        return Hash::compute( canonical.c_str(), canonical.size(), TextCase::Exact );
    }

    string CookJob::makeKeyDescription( const CookJobDesc& desc, const vector<CookInput>& listInput )
    {
        vector<const CookInput*> listSorted;
        listSorted.reserve( listInput.size() );
        for ( const CookInput& input : listInput )
        {
            listSorted.push_back( &input );
        }
        VectorUtil::sort( listSorted, []( const CookInput* pLeft, const CookInput* pRight )
        {
            if ( pLeft->_type != pRight->_type )
                return pLeft->_type < pRight->_type;
            if ( pLeft->_source != pRight->_source )
                return pLeft->_source < pRight->_source;
            return pLeft->_extension < pRight->_extension;
        } );

        // 사람이 읽을 수 있는 기준 글을 만들어 해시한다 — 칸 사이 구분자가 있어 이름 둘이 붙어 다른 이름이 되지 않는다.
        string canonical;
        canonical.append( "format=" ).append( sw::to_string( kCookFormat._version ) ).append( "\n" );
        canonical.append( "cooker=" ).append( CookCodeDigest::getName( desc.getCooker() ) ).append( "\ncode=" ).append( sw::to_string( desc.getCodeDigest() ) );
        canonical.append( "\ntarget=" ).append( desc._target ).append( "\nsettings=" ).append( sw::to_string( desc._settingsHash ) ).append( "\n" );
        if ( desc._output.empty() == false )
            canonical.append( "output=" ).append( desc._output ).append( "\n" );
        for ( const CookInput* pInput : listSorted )
        {
            canonical.append( EnumNameCache::getEnumName( pInput->_type ) ).append( "\t" ).append( pInput->_source ).append( "\t" );
            canonical.append( pInput->_extension ).append( "\t" );
            canonical.append( pInput->_contentHash.has_value() ? sw::to_string( *pInput->_contentHash ) : string( "missing" ) ).append( "\n" ); // 찾지 못한 입력은 해시 0 과 다른 글이다
        }
        return canonical;
    }
} // namespace sw
