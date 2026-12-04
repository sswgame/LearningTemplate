#include "pch.h"

#include "Dev/Tools/Cook/LocalizationCooker.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"

#include "Dev/Tools/Cook/CookCache.h"

#include "Engine/Localization/LocalizationProject.h"
#include "Engine/Localization/LocalizationSubsystem.h"

namespace sw
{
    uint32 LocalizationCooker::cookAll( const AbsolutePath& sourceRoot, const AbsolutePath& cookedDir, const CookCache& cookCache, uint32& outFailedCount )
    {
        const CookJobDesc    desc = CookJobDesc::make( "Localization", 0 ); // 쿠킹 설정이 없다 — 무엇을 굽는지는 프로젝트 파일(작업의 입력)이 정한다
        const CookPassResult pass = cookCache.cookEachSource( CookPassDesc{ sourceRoot, cookedDir, { LocalizationProject::kExtension } }, [&]( const CookSourceFile& source, CookPassResult& inoutPass )
        {
            const AbsolutePath& normalized = source.getPath();
            const string&       projectID  = source.getAssetID();

            // 어느 문화권을 구울지는 작업 밖에서 정한다(디스크 입구 — 세션이 막는 리소스 읽기가 아니다). 목록이 바뀌면 사라진 문화권의 출력은 쿠킹 끝의 정리가 지운다.
            LocalizationProject  project;
            const expected<void> read = project.loadFromFile( normalized );
            if ( read.has_value() == false )
            {
                SW_LOG_ERROR_ID( "LocalizationCooker.ProjectNotRead", "Localization cook could not read project '%#': %# (%#)", normalized.str(), read.error().message(), read.error().detail() );
                inoutPass.addFailure();
                return;
            }
            for ( const string& culture : project.collectCookedCultures() )
            {
                const string       outputID   = project.makeCookedTablePath( projectID, culture );
                const AbsolutePath outputPath = cookedDir.join( outputID );
                inoutPass.addOutput( cookCache.cookFile( desc, outputID, outputPath, [&]()
                {
                    vector<uint8> bytes;
                    if ( cookCulture( AssetID{ projectID }, culture, bytes ) == false )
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
        outFailedCount            = pass._failedCount;
        if ( pass._status == CookPassStatus::NoCookedDir || pass._status == CookPassStatus::NoSourceRoot )
            SW_LOG_ERROR_ID( "LocalizationCooker.NeedsSourceAndOutput", "Localization cook needs a source root and an output directory (--cooked-dir)." );
        else if ( pass._status == CookPassStatus::ListFailed )
            SW_LOG_ERROR_ID( "LocalizationCooker.CouldNotList", "Localization cook could not list '%#' - nothing is cooked", sourceRoot.str() );
        else
            SW_LOG_INFO_ID( "LocalizationCooker.Summary", "Localization cook: %# reused from the DDC, %# cooked, %# failed", pass._stats._reusedCount, pass._stats._cookedCount, outFailedCount );
        return pass._stats.getWrittenCount();
    }

    bool LocalizationCooker::cookCulture( const AssetID& projectID, string_view culture, vector<uint8>& outBytes )
    {
        LocalizationSubsystem manager; // 프로젝트 하나만 — 엔진 관리자의 언어 · 낱개 표가 섞이지 않는다
        if ( manager.mountProject( projectID, LocalizationScope::Game ) == false )
        {
            SW_LOG_ERROR_ID( "LocalizationCooker.ProjectNotMounted", "Localization cook: project '%#' is not (fully) loaded - culture '%#' is not cooked", projectID.view(), culture );
            return false;
        }
        if ( manager.cookBinaryTable( culture, outBytes ) == false )
        {
            // 해시 충돌은 cookBinaryTable 이 이미 알렸다. 그 밖은 화면에 나올 글이 하나도 없는 문화권이다 — 출시 문화권인데 빈 표를 싣지 않는다.
            SW_LOG_ERROR_ID( "LocalizationCooker.CultureNotCooked", "Localization cook: culture '%#' of project '%#' has no shown text (or a key hash collision above)", culture, projectID.view() );
            return false;
        }
        return true;
    }
} // namespace sw
