#include "pch.h"

#include "Dev/Tools/Cook/LocalizationCooker.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"

#include "Dev/Tools/Cook/CookCache.h"

#include "Engine/Content/CookJob.h"
#include "Engine/Localization/LocalizationProject.h"
#include "Engine/Localization/LocalizationSubsystem.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 프로젝트 하나를 올린 관리자입니다. 문화권마다 올리지 않고 처음 굽는 표에서 한 번 올려 나눠 쓴다(올리기는 모든 문화권의 표 파일을 읽는다).
         * @details 올리며 읽은 입력은 따로 받아 두었다가 표를 굽는 작업마다 다시 기록한다 — 첫 작업만 입력을 가지면 나머지 문화권은 표가 바뀌어도 다시 굽지 않는다.
         */
        struct LocalizationCookMount
        {
            LocalizationSubsystem _manager{}; // 프로젝트 하나만 — 엔진 관리자의 언어 · 낱개 표가 섞이지 않는다
            vector<CookInput>     _listInput{};
            bool                  _bTried{ false };
            bool                  _bMounted{ false };

            /** @brief 프로젝트 @p projectID 의 @p culture 표 바이트를 만듭니다(쿠킹 작업 안에서 부른다). 프로젝트를 다 읽지 못했거나 그 문화권에 화면에 나올 글이 없거나 키 해시가 겹치면 오류를 남기고 false 입니다. */
            [[nodiscard]] bool cookCulture( const CookJobDesc& desc, const AssetID& projectID, string_view culture, vector<uint8>& outBytes )
            {
                if ( _bTried == false )
                {
                    _bTried = true;
                    CookJob mountJob{ desc }; // 안쪽 작업이라 읽기가 지금 작업에도 기록된다
                    _bMounted  = _manager.mountProject( projectID, LocalizationScope::Game );
                    _listInput = mountJob.getInputs();
                }
                if ( _bMounted == false )
                {
                    SW_LOG_ERROR_ID( "LocalizationCooker.ProjectNotMounted", "Localization cook: project '%#' is not (fully) loaded - culture '%#' is not cooked", projectID.view(), culture );
                    return false;
                }
                CookJob* const pJob = CookJob::findCurrent();
                if ( pJob != nullptr )
                {
                    for ( const CookInput& input : _listInput )
                    {
                        pJob->recordInput( input );
                    }
                }
                if ( _manager.cookBinaryTable( culture, outBytes ) == false )
                {
                    // 해시 충돌은 cookBinaryTable 이 이미 알렸다. 그 밖은 화면에 나올 글이 하나도 없는 문화권이다 — 출시 문화권인데 빈 표를 싣지 않는다.
                    SW_LOG_ERROR_ID( "LocalizationCooker.CultureNotCooked", "Localization cook: culture '%#' of project '%#' has no shown text (or a key hash collision above)", culture, projectID.view() );
                    return false;
                }
                return true;
            }
        };
    } // namespace

    uint32 LocalizationCooker::cookAll( const AbsolutePath& sourceRoot, const AbsolutePath& cookedDir, const CookCache& cookCache, uint32& outFailedCount )
    {
        const CookJobDesc    desc = CookJobDesc::make( CookerID::Localization, 0 ); // 쿠킹 설정이 없다 — 무엇을 굽는지는 프로젝트 파일(작업의 입력)이 정한다
        const CookPassResult pass = cookCache.cookEachSource( CookPassDesc{ sourceRoot, cookedDir, { LocalizationProject::kExtension } }, [&]( const CookSourceFile& source, CookPassResult& inoutPass )
        {
            const AbsolutePath& normalized = source.getPath();
            const string&       projectID  = source.getAssetID();

            // 어느 문화권을 구울지는 작업 밖에서 정한다(디스크 입구 — 세션이 막는 리소스 읽기가 아니다). 목록이 바뀌면 사라진 문화권의 출력은 쿠킹 끝의 정리가 지운다.
            LocalizationProject  project;
            const expected<void> read = project.loadFromFile( normalized );
            if ( read.has_value() == false )
            {
                SW_LOG_ERROR_ID( "LocalizationCooker.ProjectNotRead", "Localization cook could not read project '%#': %#", normalized.str(), read.error() );
                inoutPass.addFailure();
                return;
            }
            LocalizationCookMount mount;
            for ( const string& culture : project.collectCookedCultures() )
            {
                const string       outputID   = project.makeCookedTablePath( projectID, culture );
                const AbsolutePath outputPath = cookedDir.join( outputID );
                inoutPass.addOutput( cookCache.cookFile( desc, outputID, outputPath, [&]()
                {
                    vector<uint8> bytes;
                    if ( mount.cookCulture( desc, AssetID{ projectID }, culture, bytes ) == false )
                        return CookOutputResult::Failed;
                    const bool bWritten = FileUtil::writeFile( outputPath, bytes.data(), bytes.size() ).has_value();
                    if ( bWritten == false )
                    {
                        SW_LOG_ERROR_ID( "LocalizationCooker.CouldNotWrite", "Localization cook could not write '%#'", outputPath.str() );
                        return CookOutputResult::Failed;
                    }
                    return CookOutputResult::Written;
                } ) );
            }
        } );
        return pass.report( "Localization cook", sourceRoot, outFailedCount );
    }
} // namespace sw
