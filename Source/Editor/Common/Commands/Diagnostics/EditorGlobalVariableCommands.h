/**
 * @file EditorGlobalVariableCommands.h
 * @brief 전역 변수 프리셋 파일 IO 커맨드
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    class AssetWriter;
    enum class AssetWriteResult : uint8;

    /** @brief 전역 변수 프리셋의 루트(`<GlobalVariablesPreset name>`)입니다. 되돌리기 단계의 글은 이름을 적지 않는다. */
    REFLECT()
    struct GlobalVariablePresetDef
    {
        REFLECT_BODY();

        PROPERTY()
        string _name;
    };

    /** @brief 프리셋의 변수 한 줄(`<Var name type value>`)입니다. */
    REFLECT()
    struct GlobalVariablePresetEntryDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _name;
        PROPERTY()
        string _type; ///< 사람이 읽으라고 적는다. 값은 등록된 변수의 형식으로 푼다
        PROPERTY( Required )
        string _value;
    };

    /**
     * @class EditorGlobalVariableCommands
     * @brief Global Variables 패널의 프리셋 저장/로드/목록을 ImGui 없이 수행합니다.
     */
    class EditorGlobalVariableCommands
    {
    public:
        /** @brief 현재 전역 변수 값을 이름 @p presetName 의 프리셋 XML 글로 만듭니다(저장과 자동 저장 사본이 같은 글이다). */
        static string makePresetText( string_view presetName );
        /** @brief 프리셋 XML 글 @p presetText 를 전역 변수에 적용합니다. 읽지 못하면 false 이고 값은 그대로입니다. */
        [[nodiscard]] static bool applyPresetText( string_view presetText );
        /** @brief 현재 전역 변수 값을 프리셋 XML로 저장합니다. */
        [[nodiscard]] static AssetWriteResult savePreset( AssetWriter& writer, const DiskPath& filePath, const string& presetName );
        /** @brief 프리셋 XML을 읽어 전역 변수에 적용합니다. */
        [[nodiscard]] static bool loadPreset( const DiskPath& filePath );
        /** @brief 프리셋 파일이 값을 적은 전역 변수(등록된 것, 테스트용 제외) 이름입니다. 읽지 못하면 비어 있습니다. */
        static vector<string> collectPresetVariables( const DiskPath& filePath );
        /** @brief 이름 @p listName 의 지금 값을 프리셋과 같은 글로 담습니다(되돌리기 단계 — `applyPresetText` 가 글에 있는 변수만 되돌린다). 없는 이름은 뺍니다. */
        static string captureValues( const vector<string>& listName );
        /** @brief 프리셋 폴더 절대 경로를 반환합니다. 게임마다 나눈 상태 폴더라 게임 팩 이름(게임의 이름)으로 가른다 — 팩 목록과 상관없다. */
        static AbsolutePath getPresetFolderPath();
        /** @brief 컴포넌트 프리셋 폴더 절대 경로를 반환합니다. 새 프리셋을 저장하는 자리라 게임 팩(팩 목록의 맨 앞) 하나다 — 언리얼도 새 에셋은 프로젝트 Content 에 저장한다. */
        static DiskPath getComponentPresetFolderPath();
        /** @brief 컴포넌트 프리셋을 고르는 목록이 훑는 폴더 — 게임이 싣는 팩마다의 `definitions/presets` 입니다(`EditorPaths::collectGamePackFolders`). 폴더가 없는 팩은 빠진다. */
        static vector<DiskPath> collectComponentPresetFolderPaths();
        /** @brief 에디터 세션 프리셋 파일 절대 경로를 반환합니다. */
        static AbsolutePath getSessionPresetPath();
        /** @brief 에디터 세션 프리셋 글입니다 — `saveSessionPreset` 가 쓸 글입니다. */
        static string makeSessionPresetText();
        /** @brief 현재 값을 에디터 세션 프리셋으로 저장합니다. */
        [[nodiscard]] static AssetWriteResult saveSessionPreset( AssetWriter& writer );
    };
} // namespace sw::editor
