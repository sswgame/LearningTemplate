/**
 * @file EditorLocalizationCommands.h
 * @brief 로컬라이제이션 프로젝트(원문 테이블과 문화권별 번역 테이블)와 게임 데이터 XML 파일을 읽고 쓰는 커맨드입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Base/Commands/Asset/LocalizationSheet.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class StopToken;
} // namespace sw

namespace sw::editor
{
    /**
     * @class EditorLocalizationCommands
     * @brief Data Table 패널의 파일 IO를 ImGui 없이 수행합니다.
     */
    REFLECT( DevReflect )
    class EditorLocalizationCommands
    {
    public:
        REFLECT_BODY( DevReflect );
        /**
         * @brief 프로젝트 하나를 테이블로 읽습니다. 번역 테이블이 없으면 그 문화권은 빈 항목이고, 있는데 못 읽으면 읽은 데까지 채운 뒤 경고하고 false 입니다.
         */
        [[nodiscard]] static bool loadLocalizationProject( string_view projectPath, LocalizationSheet& outSheet );
        /** @brief 프로젝트의 원문 · 번역 표 지금 내용의 기준(`AssetWriter::acceptRead`)입니다. 표를 읽기 바로 앞에 부른다 — 그 뒤 바깥에서 바뀐 표를 저장이 말없이 덮지 않는다. 프로젝트를 읽지 못하면 빈 목록이다. */
        [[nodiscard]] static vector<AssetReadBaseline> captureLocalizationBaseline( string_view projectPath );
        /**
         * @brief 고친 줄을 원문 테이블과 번역 테이블에 씁니다. 번역을 고친 항목은 지금 원문의 해시를 받고 검토 표시가 해제됩니다. 원문만 고친 줄의 번역은 낡은 것이 됩니다.
         * @details 표 하나라도 읽지 못했거나 줄 모양(표 번호 · 번역 칸 수)이 어긋나면 아무것도 쓰지 않는다. 깨진 번역 테이블을 덮어쓰면 그 문화권의 번역이 모두 지워진다.
         *          표들은 파일 저널(`EditorFileTransaction`) 하나로 쓴다. 하나라도 못 썼으면 앞서 쓴 표도 되돌리고 false 이며 고친 표시가 남는다.
         *          다 쓰면 실행 중인 `LocalizationSubsystem` 가 그 프로젝트를 다시 읽습니다(핫 리로드).
         */
        [[nodiscard]] static bool saveLocalizationProject( AssetWriter& writer, LocalizationSheet& inoutSheet );
        /** @brief `saveLocalizationProject` 가 쓸 수 있는 파일(원문 테이블 · 문화권마다 번역 테이블, 디스크 경로)을 @p outListPath 에 더합니다. 쓰기 전 읽기 전용 확인이 본다. */
        static void collectLocalizationFiles( const LocalizationSheet& sheet, vector<DiskPath>& outListPath );

        /** @brief 활성 게임이 싣는 팩마다의 `data` 폴더 디스크 경로입니다(`EditorPaths::collectGamePackRoots`). 폴더가 없는 팩은 빠진다. */
        static vector<GameDataFolder> collectGameDataFolders();

        /** @brief 워커 본문(`EditorBackgroundJob::start`): 프로젝트 목록을 모으고 @p request 가 고른 프로젝트의 기준과 표를 읽습니다. 종료 신호가 오르면 싣지 않는다. 읽지 못한 테이블은 경고로 남고 그 칸만 빈다. */
        static optional<LocalizationLoadResult> loadLocalizationJob( const LocalizationLoadRequest& request, const StopToken& stopToken );
        /** @brief 워커 본문: @p listDataFolder(`collectGameDataFolders`, 게임 스레드가 찾는다)마다 XML 목록을 모아 잇습니다. 종료 신호가 오르면 싣지 않는다. */
        static optional<vector<GameDataFileEntry>> collectGameDataJob( const vector<GameDataFolder>& listDataFolder, const StopToken& stopToken );

    private:
        /** @brief @p dataFolder(`collectGameDataFolders` 의 하나) 아래 XML 파일 목록을 @p outList 뒤에 더합니다. 에디터 상태를 읽지 않아 워커에서 불러도 된다. 폴더가 없거나 목록이 도중에 멈췄으면 false 입니다(`EditorContentScan::collectFiles` 와 같다). */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool collectGameDataFiles( const GameDataFolder& dataFolder, vector<GameDataFileEntry>& outList );
    };
} // namespace sw::editor
