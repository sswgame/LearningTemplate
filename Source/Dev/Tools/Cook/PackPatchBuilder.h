/**
 * @file PackPatchBuilder.h
 * @brief 두 빌드의 팩에서 패치(바뀐 파일만 담은 팩 + 패치 목록)를 만들고, 빌드의 내용 목록(`base.packbuild`)을 남깁니다.
 * @details 패치 형식과 적용 규칙은 `PackPatchManifest.h` · `PackManager::mountPackFolder` 이고(바이트는 `makeBytes` · `readFromBytes`), 이 파일은 만드는 쪽이다.
 *          - 내용 목록은 소스 트리가 아니라 베이크한 팩에서 센다. 팩이 배포되는 바이트라 쿠킹 증분 기록(팩을 다시 쓰지 않은 경우)과 상관없이 같은 값이 나온다.
 *          - 항목의 경로는 전체 가상 경로(`engine/ui/a.xml`, `game/maps/hub/a.scene.xml`)다. 팩 안에는 도메인을 뗀 경로로 들어 있고(`engine.pack` 의 `ui/a.xml`),
 *            패치 팩은 전체 경로로 담는다 — 리더가 전체 경로 해시를 먼저 찾으므로 아래 도메인 팩의 같은 파일을 덮는다.
 *          - 폴더에 패치 목록이 있으면 기본 팩의 폴더가 아니다 — 거절한다(이미 패치된 폴더에서 다음 빌드를 만들지 않는다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Engine/Data/Content/Pack/PackPatchManifest.h"
#include "Engine/Data/Content/Pack/PackStreamWriter.h"
#include "Engine/Data/Serialization/Serializer/SecretText.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 패치 목록 · 청크 목록에 서명하는 입력입니다. 제공자와 키를 함께 받아야 만들 수 있고, "서명 안 함" 은 담는 쪽의 `optional` 이 빈 것 하나다.
     * @details 개인 키 PEM 은 저장소에 없고 부르는 쪽이 저장소 밖 파일에서 읽어 넘긴다. 이 형식은 디스크에 쓰지 않는다.
     *          키는 `SecretText` 로 든다(로그 서식 · 글 직렬화로 나가지 않고 사라지거나 덮일 때 지운다).
     *          복사도 옮기기도 하지 않는다. `SecretText` 에는 옮기기가 없어 옮기기가 키 사본을 남기므로 담는 쪽이 제자리에서 만든다(`optional::emplace`).
     */
    class PackPatchSigner
    {
    public:
        PackPatchSigner( INetSecurityProvider& provider, string_view privateKeyPEM )
            : _provider{ provider }
            , _privateKeyPEM{ privateKeyPEM }
        {
        }
        PackPatchSigner( const PackPatchSigner& )            = delete;
        PackPatchSigner& operator=( const PackPatchSigner& ) = delete;
        PackPatchSigner( PackPatchSigner&& )                 = delete;
        PackPatchSigner& operator=( PackPatchSigner&& )      = delete;

        INetSecurityProvider& getProvider() const { return _provider; }
        /** @brief ES256(P-256) PKCS#8 PEM 입니다. */
        const SecretText& getPrivateKeyPEM() const { return _privateKeyPEM; }

    private:
        INetSecurityProvider& _provider;
        SecretText            _privateKeyPEM;
    };

    /** @brief 두 빌드 사이의 차이입니다. 두 목록 모두 경로 사전순으로 정렬돼 있습니다. */
    struct PackDelta
    {
        vector<string> _listChangedPath{}; ///< 새로 생겼거나 내용이 바뀐 경로(패치 팩에 담는다)
        vector<string> _listRemovedPath{}; ///< 목표 빌드에 없는 경로(패치 목록의 지움으로 적는다)

        /**
         * @brief 기본 빌드 @p listBase 에서 목표 빌드 @p listTarget 로 가는 차이를 셉니다.
         * @details 한 목록 안에 같은 경로가 두 번 있으면 오류를 남기고 false 다(어느 쪽이 맞는지 정할 수 없다). 결과는 경로 사전순이다(같은 입력이면 같은 패치).
         */
        [[nodiscard]] static bool tryCompute( const vector<PackContentEntry>& listBase, const vector<PackContentEntry>& listTarget, PackDelta& outDelta );
    };

    /** @brief 패치 만들기입니다. 상태가 없습니다. */
    REFLECT( DevReflect )
    struct PackPatchBuilder
    {
        REFLECT_BODY( DevReflect );
        /** @struct BuildParams @brief 패치 하나를 만드는 입력입니다. `_signer` 만 선택이고 나머지는 필수입니다. */
        struct BuildParams
        {
            optional<PackPatchSigner> _signer{};             ///< 선택. 있으면 패치 목록에 팩 해시와 서명을 적는다. 없으면 서명 없는 패치(스토어가 무결성을 맡는 채널)
            AbsolutePath              _packsFolder{};        ///< 새 빌드의 기본 팩 폴더(`App --cook-packs` 가 쓴 `-pack-dir`)
            AbsolutePath              _previousRecordPath{}; ///< 이전 빌드의 내용 목록 파일(`*.packbuild`)
            string                    _newBuild{};           ///< 새 빌드 번호. 파일 이름에 들어가므로 글자 · 숫자 · `.` · `_` · `-` 만 쓴다
            AbsolutePath              _outputFolder{};       ///< 패치 팩 · 패치 목록 · 새 빌드의 내용 목록을 쓸 폴더
            PackWriterDesc            _writerDesc{};         ///< 패치 팩의 압축(팩 쿠킹 설정과 같은 값을 쓴다)
        };

        /** @brief 빌드 번호로 쓸 수 있는 글인지 봅니다(비어 있지 않고 글자 · 숫자 · `.` · `_` · `-` 만). */
        static bool isValidBuildName( string_view build );

        /** @brief @p packsFolder 의 팩 내용 목록을 빌드 @p build 의 기록으로 @p recordPath 에 씁니다(기본 팩 폴더에는 `PackBuildRecord::kFileName`). */
        [[nodiscard]] static bool writeBuildRecord( const AbsolutePath& packsFolder, string_view build, const AbsolutePath& recordPath );
        /** @brief 패치를 쓰지 않는 빌드의 기록(`PackPatchMode::None`, 번호 · 내용 목록 없음)을 @p recordPath 에 씁니다. 빌드 번호를 주지 않은 쿠킹이 쓴다 — 기록이 없는 것으로 대신하지 않는다. */
        [[nodiscard]] static bool writeNoPatchingRecord( const AbsolutePath& recordPath );

        /**
         * @brief 이전 빌드 기록과 새 팩의 차이로 패치 팩 · 패치 목록 · 새 빌드의 내용 목록을 `_outputFolder` 에 씁니다.
         * @details 바뀐 파일이 없고 지운 파일도 없으면 거절한다(빈 패치는 배포할 이유가 없다). 새 빌드 번호가 이전과 같아도 거절한다.
         */
        [[nodiscard]] static bool makePatch( const BuildParams& params );

    private:
        /** @brief 패치 팩 파일 이름입니다(`patch_<빌드>.pack`). 기본 팩 우선순위 규칙의 `patch_` 접두사와 같다. */
        FUNCTION( TestCallable )
        static string makePatchPackFileName( string_view build );
        /** @brief 패치 목록 파일 이름입니다(`patch_<빌드>.packpatch`). */
        FUNCTION( TestCallable )
        static string makeManifestFileName( string_view build );
        /**
         * @brief @p packsFolder 의 모든 기본 팩이 담은 파일의 전체 가상 경로와 내용 해시를 모읍니다(경로 사전순).
         * @return 폴더에 패치 목록이 있거나, 팩을 열지 못했거나, 같은 전체 경로가 두 팩에 있으면 이유를 남기고 false 입니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool collectBuildEntries( const AbsolutePath& packsFolder, vector<PackContentEntry>& outListEntry );
    };
} // namespace sw
