// 로컬라이제이션 프로젝트마다 원문 문화권과 출시 문화권(`stagedCultures`)의 이진 번역 표(`.locres`)를 굽는 쿠킹 단계입니다(감사 A-16).
// 배포본(쿠킹본을 읽는 구성)은 저작 파일(원문 표 · 번역 표 XML)을 파싱하지 않고 조회 사슬에 든 문화권의 표만 읽는다(`LocalizationSubsystem::mountProject`).
// 언리얼 `.locres` 와 같은 자리다 — 낡은 · 검토 번역은 쿠킹이 미리 뺀다. 출력 이름은 `LocalizationProject::makeCookedTablePath` 하나가 정한다.
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/Cook/CookCache.h"
#include "Dev/Tools/Cook/CookStage.h"

#include "Engine/Data/Content/CookJob.h"
#include "Engine/Text/Localization/LocalizationProject.h"
#include "Engine/Text/Localization/LocalizationSubsystem.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 프로젝트 하나를 올린 관리자입니다. 문화권마다 올리지 않고 처음 굽는 표에서 한 번 올려 나눠 쓴다(올리기는 모든 문화권의 표 파일을 읽는다).
         * @details 올리며 읽은 입력은 따로 받아 두었다가 표를 굽는 작업마다 다시 기록한다 — 첫 작업만 입력을 가지면 나머지 문화권은 표가 바뀌어도 다시 굽지 않는다.
         */
        struct LocalizationSourceCache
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
                CookJob::replayInputs( _listInput );
                if ( _manager.cookBinaryTable( culture, outBytes ) == false )
                {
                    // 해시 충돌은 cookBinaryTable 이 이미 알렸다. 그 밖은 화면에 나올 글이 하나도 없는 문화권이다 — 출시 문화권인데 빈 표를 싣지 않는다.
                    SW_LOG_ERROR_ID( "LocalizationCooker.CultureNotCooked", "Localization cook: culture '%#' of project '%#' has no shown text (or a key hash collision above)", culture, projectID.view() );
                    return false;
                }
                return true;
            }
        };

        struct LocalizationCooker
        {
            /**
             * @brief 콘텐츠 루트의 프로젝트(`*.locproject.xml`)마다 쿠킹된 문화권(`LocalizationProject::collectCookedCultures`)의 표를 `<스테이징>/<에셋 id>` 에 굽습니다.
             * @details 출력 하나가 쿠킹 작업 하나다 — 입력(프로젝트 · 원문 표 · 그 문화권 번역 표)은 작업 안의 읽기로 기록된다. 문화권 목록은 작업 밖에서 프로젝트 파일을 읽어 정한다.
             *          프로젝트를 읽지 못함 · 화면에 나올 글이 없는 문화권 · 해시 충돌 · 쓰기 실패를 실패로 센다.
             */
            static CookStageResult cookAll( const CookStageContext& context )
            {
                const CookCache&            cookCache = context._cookCache;
                const AbsolutePath&         cookedDir = context._cookedDir;
                const CookJobDesc           desc      = CookJobDesc::make( CookerID::Localization, 0 ); // 쿠킹 설정이 없다 — 무엇을 굽는지는 프로젝트 파일(작업의 입력)이 정한다
                const CookCache::PassResult pass      = cookCache.cookEachSource( CookPassDesc{ context._contentRoot, cookedDir, { LocalizationProject::kExtension } }, [&]( const CookSourceFile& source, CookCache::PassResult& inoutPass )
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
                    LocalizationSourceCache mount;
                    for ( const string& culture : project.collectCookedCultures() )
                    {
                        const string       outputID   = project.makeCookedTablePath( projectID, culture );
                        const AbsolutePath outputPath = cookedDir.join( outputID );
                        // 표는 프로젝트 · 원문 · 번역 글만 읽어 만든다(오브젝트를 짓지 않고 코드가 태그를 묻지 않는다) — 그 글이 조건을 쓰지 않으면 클라이언트 · 서버 · 플랫폼이 한 출력을 나눠 쓴다.
                        inoutPass.addOutput( cookCache.cookFile( desc, outputID, outputPath, [&]
                        {
                            vector<uint8> bytes;
                            if ( mount.cookCulture( desc, AssetID{ projectID }, culture, bytes ) == false )
                                return CookOutputResult::Failed;
                            const bool bWritten = FileUtil::writeFile( outputPath, bytes ).has_value();
                            if ( bWritten == false )
                            {
                                SW_LOG_ERROR_ID( "LocalizationCooker.CouldNotWrite", "Localization cook could not write '%#'", outputPath.str() );
                                return CookOutputResult::Failed;
                            }
                            return CookOutputResult::Written;
                        }, CookTagUse::InputCondition ) );
                    }
                } );
                CookStageResult             result;
                result._writtenCount = pass.report( "Localization cook", context._contentRoot, result._failedCount );
                return result;
            }
        };
    } // namespace

    SW_STATIC_REGISTRATION( cookStage, CookStage, CookStageAutoRegister, localizationTables, "localization tables", 500, SW_FALSE, &LocalizationCooker::cookAll );
} // namespace sw
