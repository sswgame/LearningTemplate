/**
 * @file AssetImportRules.h
 * @brief 임포터 · 에디터 · 쿠커만 묻는 정체성 규칙입니다 — 임포트 원본의 확장자, 장부 자리, 원본 → 산출물 짝짓기, 디스크 파일에 새 정체성을 주거나 지키는 일, 임포트 · 팩 설정의 경로 패턴 매칭.
 * @details 규칙 표와 런타임도 쓰는 자리 계산(산출물 ↔ 원본, GUID 읽기)은 엔진의 `AssetIdentityRules` 다. 이 형식은 그 표를 빌려 답만 하고 값을 따로 들지 않는다.
 *          배포는 원본을 임포트하거나 에셋을 새로 만들지 않아 DevTools 에 있다(유니티 AssetDatabase 의 에디터 전용 함수 자리).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"

namespace sw
{
    class AbsolutePath;
    struct AssetMeta;

    /**
     * @class AssetImportRules
     * @brief 정체성 규칙 표(`AssetIdentityRules`) 위의 임포트 · 저작 규칙입니다. 표를 참조로 빌리므로 표보다 오래 두지 않는다(부르는 자리에서 만들어 쓴다).
     */
    class SW_DEV_TOOLS_API AssetImportRules
    {
    public:
        /** @brief `matchImportedOutputs` 가 어느 원본에서도 나오지 않은 산출물에 적는 번호입니다. */
        static constexpr size_t kNoImportedSource = static_cast<size_t>( -1 );

        /** @param rules 규칙 표입니다(기동 때 읽은 `EngineDefaultAssetsSubsystem::getIdentityRules`, 또는 `AssetIdentityProjectRules::load` 로 읽은 것). */
        explicit AssetImportRules( const AssetIdentityRules& rules );
        explicit AssetImportRules( AssetIdentityRules&& ) = delete; ///< 임시 표를 빌리면 다음 줄에서 사라진다

        /**
         * @brief 원본 폴더 이름(`AssetImportedFolder::_folder` — `textures` · `voice`)이 @p sourceFolder 인 줄들의 원본 확장자(`.png`)를 하나씩 @p func 에 넘깁니다(줄이 겹치면 같은 확장자가 다시 나온다).
         *        그런 줄이 없으면 단언입니다(임포터의 폴더 이름과 규칙이 어긋났다).
         */
        template <typename Func>
        void forEachSourceExtension( string_view sourceFolder, Func&& func ) const
        {
            bool bFound = false;
            for ( const AssetImportedFolder& imported : _rules._listImportedFolder )
            {
                if ( imported._folder != sourceFolder )
                    continue;
                bFound = true;
                for ( const string& extension : imported._listSourceExtension )
                {
                    func( string_view{ extension } );
                }
            }
            assertSourceFolder( bFound, sourceFolder );
        }
        /**
         * @brief @p path 의 확장자가 원본 폴더 @p sourceFolder("textures")에서 임포트하는 원본이면 true 입니다(폴더 자리는 보지 않는다, 대소문자 무시).
         * @details 원본 확장자의 정본이다 — 임포터 · 에디터 종류 판정 · 파일 감시 · 가져오기 대화상자 · 참조 검사 · 파이썬 도구가 같은 목록을 본다.
         */
        [[nodiscard]] bool isImportSource( string_view sourceFolder, string_view path ) const;

        /**
         * @brief 원본 폴더 @p sourceFolderID(`raw/common/models` · 팩 포함 원본 `common/voice`)의 임포트 장부 id(`common/models/<digestFileName>`)입니다.
         * @details 장부는 원본 트리가 아니라 산출물 곁에 두고 함께 커밋한다 — 받은 체크아웃이 원본 해시로 산출물이 최신인지 알아 다시 굽지 않는다(언리얼 .uasset 의 원본 해시 자리).
         *          맞출 수 없는 id 면 빈 글입니다. 디스크 자리는 `AssetPaths::joinContentPath` 다.
         */
        [[nodiscard]] static string makeImportDigestID( string_view sourceFolderID, string_view digestFileName );
        /** @brief 원본 줄기 폴더 @p sideFolderID(`common/models/a`)의 형식 폴더 쪽 자리들(`common/animation/a` · `common/materials/a` · `common/rigs/a`)입니다. 형식 폴더로 나누지 않는 자리면 비어 있습니다. */
        [[nodiscard]] vector<string> makeFormatFolderIDs( string_view sideFolderID ) const;

        /**
         * @brief 원본 목록 @p listSourceID 와 산출물 후보 목록 @p listOutputID 를 짝짓습니다(원본 → 산출물). 산출물마다 그 원본의 번호를, 목록의 어느 원본에서도 나오지 않았으면
         *        `kNoImportedSource` 를 @p outListSourceIndex 에 씁니다(길이는 @p listOutputID 와 같다). 디스크를 보지 않는다.
         * @details 짝은 `AssetIdentityRules::collectImportedSources` 하나로 정한다(가까운 원본 후보가 먼저). 원본 id 는 대소문자를 가리지 않는다. 콘텐츠 브라우저의 하위 에셋과 참조 찾기가 쓴다.
         */
        void matchImportedOutputs( const vector<string>& listSourceID, const vector<string>& listOutputID, vector<size_t>& outListSourceIndex ) const;
        /**
         * @brief 원본 @p sourceID 의 산출물 id 를 디스크(@p contentRoot)에서 모아 @p outListOutputID 끝에 더합니다.
         * @details 짝 폴더에서 `<줄기>.*` 파일과 `<줄기>/` 아래, 형식 폴더(`makeFormatFolderIDs`) 직속 파일 가운데 자기 정체성이 없는 것(`AssetIdentityRules::hasOwnIdentity`)만 읽고
         *          `matchImportedOutputs` 로 거른다. 유니티가 모델 아래에 보이는 하위 에셋 목록 자리다. 원본 하나를 다루는 쪽(참조 찾기)이 쓴다.
         */
        void collectImportedOutputs( const AbsolutePath& contentRoot, string_view sourceID, vector<string>& outListOutputID ) const;
        /** @brief 산출물 @p outputID 의 원본 가운데 디스크(@p contentRoot 기준)에 있는 첫 원본 id 입니다(`collectImportedSources` 순서). 산출물이 아니거나 원본이 없으면 빈 글입니다. */
        [[nodiscard]] string findImportedSource( const AbsolutePath& contentRoot, string_view outputID ) const;

        /**
         * @brief 막 생긴 파일 @p absPath(에셋 id @p assetID)에 새 GUID 를 줍니다. 베낀 파일의 옛 서술은 새 것으로 바꾼다(복사본은 새 에셋이다).
         * @return 읽거나 쓰지 못하면 오류를 남기고 false 입니다. 정체성이 없는 파일(건너뛰는 파일 · `.meta` 자신)은 할 일이 없어 true 입니다.
         */
        [[nodiscard]] bool assignNewIdentity( const AbsolutePath& absPath, string_view assetID ) const;
        /**
         * @brief 에셋 @p targetAbs 의 내용을 @p newContentAbs 의 바이트로 바꾸고 정체성(GUID)은 그대로 둡니다 — 지우고 다시 만들면 새 GUID 가 되어 가리키던 참조가 끊긴다.
         * @details 바이트만 바꾼다(곁의 `.meta` 는 그대로). 쓰기가 지면 옛 바이트로 되돌린다.
         * @return 대상에 정체성이 없거나(`.meta` 없음 — `asset-ids --fix` 먼저) 읽기 · 쓰기가 지면 오류를 남기고 false 입니다(디스크는 시작 상태).
         */
        [[nodiscard]] bool replaceContentKeepingIdentity( const AbsolutePath& targetAbs, string_view targetID, const AbsolutePath& newContentAbs ) const;
        /** @brief 서술 @p inoutMeta 를 원본을 @p sourcePath 로 옮긴 것으로 고칩니다 — 이름만 바꾸고 GUID · 내용 주소 · 임포트 예외 · 산출물 표는 그대로입니다(읽은 서술에만 부른다). */
        static void renameSource( AssetMeta& inoutMeta, string_view sourcePath );

        /**
         * @brief 경로 패턴 @p pattern 이 @p path(`/` 구분, 호출부가 구분자를 맞춘다)에 맞는지 봅니다. 팩 쿠커 · 설정 파일 참조 검사 · 에디터 임포트 규칙이 함께 쓰는 마디 매칭입니다.
         * @details `/` 없는 패턴은 파일 이름에만 맞춥니다. `/` 가 있으면 경로를 마디(폴더 이름 · 파일 이름) 단위로 맞춥니다.
         *          마디 안의 `*` · `?` 는 마디를 넘지 않고, 마디 하나가 통째로 `**` 이면 0 개 이상의 마디에 맞습니다. 대소문자는 가리지 않습니다.
         */
        [[nodiscard]] static bool matchesPathPattern( string_view pattern, string_view path );
        /** @brief @p listPattern 가운데 하나라도 @p path 에 맞으면 true 입니다(`matchesPathPattern`). 빈 목록은 아무것에도 맞지 않는다. */
        [[nodiscard]] static bool matchesAnyPathPattern( const vector<string>& listPattern, string_view path );

    private:
        static void assertSourceFolder( bool bFound, string_view sourceFolder );

    private:
        const AssetIdentityRules& _rules;
    };
} // namespace sw
