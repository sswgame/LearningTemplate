/**
 * @file MaterialGraphCooker.h
 * @brief 그래프를 생성물(`<도메인>/shaders/material_graph/<줄기>_<해시>.hlsl` · `<그래프 옆>.gen.material`)로 바꿔 소스 트리에 씁니다. 셰이더 쿠킹이 시작할 때, 에디터의 임포터,
 *        헤드리스 명령 `App --refresh-material-graphs` · `--check-material-graphs` 가 부릅니다.
 * @details 생성물은 소스 트리에 둔다 — 그 뒤는 손으로 쓴 셰이더 · 머티리얼과 같은 쿠킹 입력이다(셰이더 스탬프가 내용 해시로 추적하고, 머티리얼은 요청 수집과 팩이 그대로 읽는다).
 *          런타임은 생성물만 읽고 배포에는 이 코드가 없다(`Dev/`). 언리얼은 파생 캐시에 두지만, 이 엔진은 셰이더 소스 해석이 에셋 경로 하나라 같은 길을 태우는 쪽이 작다(기억에 의존).
 *          내용이 바뀌면 파일 이름이 바뀐다. PSO · 리플렉션 캐시가 경로를 열쇠로 하므로, 새 내용을 새 경로로 내면 무효화 코드 없이 Debug 밖의 개발 구성에서도 핫 리로드가 된다(`ShaderRecompiler` 는 Debug 전용이다).
 *          쿠킹은 바이트가 같으면 쓰지 않는다 — 깨끗한 트리에서 쿠킹이 소스를 건드리지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/File/FileWritePolicy.h"
#include "Core/Path/AbsolutePath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AssetPaths;
    class MaterialGraphNodeLibrary;
    struct MaterialGraphCompileResult;

    /** @brief 생성물을 맞출 입력입니다(에셋 id). `MaterialGraphCooker::collectSources` 가 콘텐츠 트리를 한 번 훑어 모은다. */
    struct MaterialGraphSourceList
    {
        vector<string> _listLibraryID{};   ///< 팩 노드 선언(`.matnodes.xml`)
        vector<string> _listGraphID{};     ///< 그래프(`.materialgraph.xml`)
        bool           _bComplete{ true }; ///< 훑기에 지면 false 다(오류는 훑기가 남긴다)
    };

    /** @brief 그래프 하나의 생성물 자리입니다(에셋 id). */
    REFLECT( DevReflect )
    struct SW_DEV_TOOLS_API MaterialGraphCooker
    {
        REFLECT_BODY( DevReflect );
        string _shadersFolder; ///< 셰이더가 드는 폴더(`game/x/shaders/material_graph`)
        string _stem;          ///< 파일 이름 줄기 — `materials/` 아래 경로를 `_` 로 이은 것(`a/b` 와 `a_b` 가 겹칠 수 있어 `claimStem` 이 한 갱신 안에서 막는다)
        string _materialPath;  ///< 베이스 머티리얼(`game/x/materials/a/b.gen.material`)

        /** @brief 생성된 머티리얼의 접미사입니다. */
        static constexpr string_view kGeneratedMaterialSuffix = ".gen.material";

        /** @brief 그래프 @p graphID 의 생성물 자리를 정합니다. 경로에 `/materials/` 칸이 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] static bool tryMakeGeneratedPaths( string_view graphID, MaterialGraphCooker& outPaths );
        /**
         * @brief 편집기 미리보기의 자리입니다 — 작업 도메인(`scratch`, 쿠킹이 훑지 않는다)이라 저장 전 편집이 콘텐츠를 건드리지 않습니다.
         * @details 줄기 끝에 그래프 경로의 해시를 붙여 그래프마다 자리가 다르다(모든 도메인이 scratch 폴더 하나를 같이 쓰고, 생성물이 아니라 이름이 바뀌어도 된다).
         */
        [[nodiscard]] static MaterialGraphCooker makePreviewPaths( const MaterialGraphCooker& paths );
        /** @brief 셰이더 파일의 에셋 id 입니다. */
        [[nodiscard]] static string makeShaderPath( const MaterialGraphCooker& paths, const MaterialGraphCompileResult& result );
        /**
         * @brief 컴파일 결과를 @p paths 자리에 씁니다(바이트가 같으면 쓰지 않는다). 같은 줄기의 옛 해시 셰이더는 지웁니다.
         * @return 쓰지 못하면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool writeGenerated( const AssetPaths& assetPaths, string_view graphID, const MaterialGraphCooker& paths, const MaterialGraphCompileResult& result, uint32* pOutWrittenCount );
        /**
         * @brief @p contentRoot 아래 팩 노드 선언과 그래프의 에셋 id 를 트리 훑기 한 번으로 모읍니다. 워커에서 불러도 됩니다.
         */
        [[nodiscard]] static MaterialGraphSourceList collectSources( const AbsolutePath& contentRoot );
        /**
         * @brief @p sources 의 모든 그래프를 생성물로 맞춥니다. 하위 그래프가 바뀌면 쓰는 쪽도 달라지므로 늘 전부 봅니다(그래프 수가 적고 바뀌지 않으면 쓰지 않는다).
         *        팩 노드 종류를 자기 표에 읽어 전역 상태를 바꾸지 않으므로 워커에서 불러도 됩니다.
         * @param pOutChangedCount 쓴 파일 수(`Apply`)나 낡은 그래프 수(`CheckOnly`)를 더한다.
         * @return 하나라도 실패하면 false 입니다(나머지는 계속 본다). 쿠킹은 이것을 실패로 센다. 낡음은 실패가 아니다(부르는 쪽이 센 값으로 정한다).
         */
        [[nodiscard]] static bool cookSources( const AssetPaths& assetPaths, const MaterialGraphSourceList& sources, WriteMode mode, uint32* pOutChangedCount );
        /** @brief `collectSources` 다음에 `cookSources` 입니다(헤드리스 명령 · 셰이더 쿠킹). */
        [[nodiscard]] static bool cookAll( const AssetPaths& assetPaths, const AbsolutePath& contentRoot, WriteMode mode, uint32* pOutChangedCount );

    private:
        /** @brief 생성물 @p assetID 를 쓸 자리입니다(`DevToolsAssetWriteKey`). 풀지 못하면 빈 값입니다. */
        [[nodiscard]] static optional<AbsolutePath> openForWrite( const AssetPaths& assetPaths, string_view assetID );
        /** @brief `writeGenerated` 가 쓸 글과 디스크가 같은지만 봅니다(같은 줄기의 옛 해시 셰이더가 남아도 낡음). 낡았으면 오류를 남기고 false 입니다. */
        [[nodiscard]] static bool validateGenerated( const AssetPaths& assetPaths, string_view graphID, const MaterialGraphCooker& paths, const MaterialGraphCompileResult& result );
        /**
         * @brief 이 갱신에서 @p paths 의 셰이더 줄기(폴더 + 줄기)를 @p graphID 몫으로 잡습니다. 다른 그래프가 이미 잡았으면 두 그래프를 오류로 남기고 false 입니다.
         * @details 줄기가 같은 두 그래프는 같은 `<줄기>_<해시>.hlsl` 이름 자리를 써서, 쓸 때마다 서로의 셰이더를 옛 것으로 지우고 서술(GUID)을 옮겨 붙인다.
         *          부호화를 바꾸면 커밋된 생성물 이름이 모두 바뀌므로(다시 생성해야 한다) 이름은 두고 겹침을 거절한다.
         * @param inoutMapStemOwner 줄기 열쇠 → 잡은 그래프 id(갱신 한 번 동안 부르는 쪽이 든다)
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool claimStem( unordered_map<string, string>& inoutMapStemOwner, const MaterialGraphCooker& paths, string_view graphID );
        /**
         * @brief 그래프 하나를 읽고 컴파일해 씁니다(하위 그래프는 혼자 머티리얼이 되지 않아 건너뛴다). 문제는 노드 이름과 함께 오류로 남기고 false 입니다.
         * @param types 이 갱신이 읽은 노드 종류 표입니다.
         * @param mode `CheckOnly` 면 쓰지 않고, 디스크의 생성물이 쓸 글과 다르면 오류를 남기고 @p pOutChangedCount 에 센다.
         * @param inoutMapStemOwner 이 갱신에서 앞선 그래프가 잡은 줄기(`claimStem`) — 겹치면 쓰지 않고 실패다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool cookGraph( const AssetPaths& assetPaths, const MaterialGraphNodeLibrary& types, string_view graphID, WriteMode mode, unordered_map<string, string>& inoutMapStemOwner, uint32* pOutChangedCount );
    };

} // namespace sw
