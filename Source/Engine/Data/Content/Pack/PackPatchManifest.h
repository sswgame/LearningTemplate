/**
 * @file PackPatchManifest.h
 * @brief 팩 단위 차분 배포(패치)의 형식입니다 — 두 빌드의 내용 목록에서 바뀐 · 지운 경로를 셈하고, 패치 목록에 서명하고 확인하고,
 *        설치된 빌드에서 목표 빌드까지 이어지는 패치 순서를 정합니다.
 * @details 패치 목록(`*.packpatch`) · 빌드 기록(`*.packbuild`)은 바이너리 파일이다(`kFormat`, 배포 팩 폴더에 평문 목록을 두지 않는다).
 *          패치 하나는 팩 하나(바뀐 · 새 파일)와 목록 하나(어느 빌드에서 어느 빌드로, 지운 경로)다. 런타임은 패치 팩을 기본 팩보다 높은 우선순위로
 *          지움 목록과 함께 마운트한다(`PackManager::mountPatchPack`).
 *          빌드 번호는 목록에 적힌 글 그대로 비교한다 — 대소 비교를 하지 않는다(순서는 목록의 from → to 사슬이 정한다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Data/Content/Pack/PackReader.h"

#include "Foundation/Network/Security/NetSecurityConstant.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class INetSecurityProvider;
} // namespace sw

namespace sw
{
    /** @brief 팩 목록 서명을 확인한 결과입니다. 부르는 쪽이 목록 종류에 맞는 로그를 남긴다. */
    ENUM()
    enum class PackSignatureCheck : uint8
    {
        Verified = 0, ///< 신뢰 키로 확인했다
        WrongKey,     ///< 공개 키가 ES256(P-256)이 아니다
        Malformed,    ///< 서명 글이 소문자 16 진 128 자가 아니다
        Mismatch      ///< 서명이 이 바이트 · 이 키와 맞지 않는다
    };

    /**
     * @brief 팩 목록(패치 목록 · 청크 목록)의 ES256 서명입니다. 서명할 바이트는 부르는 쪽이 정하고, 이 형식은 서명 · 확인과 서명 글의 꼴(소문자 16 진 r ‖ s)만 맡는다.
     * @details 두 목록이 같은 서명자(`-patch-sign-key`)와 같은 신뢰 키(`PackPatchTrust`)를 쓴다. 언리얼도 Crypto.json 의 키 쌍 하나로 모든 pak 에 서명한다.
     */
    struct SW_API PackSignature
    {
        /** @brief @p payload 에 ES256 으로 서명해 @p outSignatureHex(소문자 16 진 128 자)에 담습니다. 제공자가 지거나 서명 길이가 64 바이트가 아니면 false 입니다(어느 목록인지는 부르는 쪽이 남긴다). */
        [[nodiscard]] static bool trySign( INetSecurityProvider& provider, string_view privateKeyPem, string_view payload, string& outSignatureHex );
        /** @brief @p signatureHex 가 @p payload 의 서명인지 @p publicKey 로 확인합니다. 대문자 16 진은 꼴이 틀린 것으로 본다(같은 바이트가 두 글로 서명되지 않게). */
        [[nodiscard]] static PackSignatureCheck verify( INetSecurityProvider& provider, const NetPublicKey& publicKey, string_view payload, string_view signatureHex );
    };
} // namespace sw

namespace sw
{
    /** @brief 빌드 하나의 팩 내용 항목입니다. 경로는 가상 상대 경로이고 해시는 압축 전 바이트 그대로의 `Hash::compute` 값입니다(쿠커가 채운다, CR 도 센다). */
    struct SW_API PackContentEntry
    {
        string _path{};
        uint64 _contentHash{ 0 };

        /** @brief 같은 항목인지 견줄 경로 키입니다. 런타임 팩 조회(`PackStreamWriter::makePathHash`)처럼 대소문자 · 구분자를 접어 `A.xml` 과 `a.xml` 을 한 항목으로 본다. */
        static string makePathKey( string_view path );
    };
} // namespace sw

namespace sw
{
    /** @brief 두 빌드 사이의 차이입니다. 두 목록 모두 경로 사전순으로 정렬돼 있습니다. */
    struct SW_API PackDelta
    {
        vector<string> _listChangedPath{}; ///< 새로 생겼거나 내용이 바뀐 경로(패치 팩에 담는다)
        vector<string> _listRemovedPath{}; ///< 목표 빌드에 없는 경로(패치 목록의 지움으로 적는다)

        /**
         * @brief 기본 빌드 @p listBase 에서 목표 빌드 @p listTarget 로 가는 차이를 셉니다.
         * @details 한 목록 안에 같은 경로가 두 번 있으면 오류를 남기고 false 다(어느 쪽이 맞는지 정할 수 없다). 결과는 경로 사전순이다(같은 입력이면 같은 패치).
         */
        [[nodiscard]] static bool compute( const vector<PackContentEntry>& listBase, const vector<PackContentEntry>& listTarget, PackDelta& outDelta );
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 설치 빌드가 패치를 받는 방식입니다. 빌드 기록(`base.packbuild`)에 바이트 하나로 늘 적히고, 모르는 값이면 읽기가 거절한다.
     * @details 기록이 팩 안이 아니라 팩 폴더 옆 파일인 것이 이 결정의 핵심이다 — 팩을 마운트하기 전에 읽어야 하기 때문이다. 바이트 값이 파일 계약이라 열거자 값을 바꾸지 않는다.
     */
    ENUM()
    enum class PackPatching : uint8
    {
        Chain = 0, ///< 목록 파일의 사슬로 패치를 얹는다(스팀 밖 채널 · 콘텐츠 핫픽스)
        None       ///< 패치를 쓰지 않는다. 스토어가 새 빌드를 통째로 준다(스팀). 이 폴더에 패치 목록이 있으면 오류다
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 빌드 하나의 내용 목록 파일(머리 · 패치 방식 바이트 · `Chain` 이면 빌드 번호와 경로 + 내용 해시 목록)입니다.
     * @details 기본 팩을 구울 때 팩 폴더에 `PackBuildRecord::kFileName` 으로 남기고(설치된 빌드의 출처), 다음 빌드의 패치를 만들 때 이전 빌드의 목록으로 읽는다.
     */
    struct SW_API PackBuildRecord
    {
        string                   _build{};                         ///< 빌드 번호(글 그대로 비교한다). `None` 이면 비어 있다
        vector<PackContentEntry> _listEntry{};                     ///< 전체 가상 경로 + 내용 해시(경로 사전순). `None` 이면 비어 있다
        PackPatching             _patching{ PackPatching::Chain }; ///< 이 빌드가 패치 사슬을 쓰는가. 파일에는 늘 명시한다

        static constexpr FormatDesc  kFormat{ "SWPB" };             ///< 빌드 기록 파일의 바이트 형식
        static constexpr string_view kFileName  = "base.packbuild"; ///< 팩 폴더에서 설치된(기본) 빌드를 밝히는 파일
        static constexpr string_view kExtension = ".packbuild";     ///< 빌드 내용 목록 파일의 이름 끝(이전 빌드의 목록을 보관할 때)

        /** @brief 기록을 바이트로 씁니다. 항목은 경로 사전순으로 쓴다(같은 기록이면 같은 바이트). `None` 은 번호 · 항목을 쓰지 않는다. */
        void makeBytes( vector<uint8>& outBytes ) const;
        /**
         * @brief `makeBytes` 가 쓴 바이트를 읽습니다. 다 맞을 때만 이 기록을 바꿉니다.
         * @return 머리 · 판이 다르거나, 바이트가 모자라거나 남거나, 패치 방식이 모르는 값이거나, `Chain` 인데 빌드 번호가 없거나, 같은 경로가 두 번이면 이유를 남기고 false 입니다.
         */
        [[nodiscard]] bool readFromBytes( const uint8* pData, size_t byteCount, string_view sourceLabel );
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 패치 목록 파일 하나(머리 · from · to · 팩 이름 · 색인 요약 · 서명 · 지운 경로 목록)입니다.
     * @details 색인 요약(패치 팩 색인 구역의 SHA-256, 소문자 16 진 64 자)과 서명(ES256 r ‖ s, 소문자 16 진 128 자)은 둘이 함께 있거나 함께 없다. 서명은 목록의
     *          내용(`PackPatchManifest::makeSigningPayload`)에 걸고, 색인은 그 안의 요약이, 페이로드는 색인 안의 블록 요약이 묶는다(언리얼 pak `.sig` 블록 해시 표 자리).
     *          확인 비용이 색인 크기에만 비례하고 팩 크기 한도(예전 2 GiB)가 없다. 서명이 없는 목록은 시작 마운트가 신뢰 설정을 받았을 때만 거절한다.
     *          목록 판: 서명 글 머리 `SWPackPatch2`(예전 `packSHA256` 의 팩 전체 요약 목록은 서명이 맞지 않아 거절된다).
     */
    struct SW_API PackPatchManifest
    {
        string         _fromBuild{};       ///< 이 패치를 얹을 수 있는 빌드
        string         _toBuild{};         ///< 얹은 뒤의 빌드
        string         _packFileName{};    ///< 패치 팩 파일 이름(목록 파일과 같은 폴더)
        vector<string> _listRemovedPath{}; ///< 지운 경로(가상 상대 경로)
        string         _indexSHA256Hex{};  ///< 패치 팩 색인 구역의 SHA-256. 서명하지 않은 목록은 비어 있다
        string         _signatureHex{};    ///< 목록 내용의 ES256 서명. 서명하지 않은 목록은 비어 있다

        static constexpr FormatDesc  kFormat{ "SWPP" };         ///< 패치 목록 파일의 바이트 형식
        static constexpr string_view kExtension = ".packpatch"; ///< 패치 목록 파일의 이름 끝

        /** @brief 목록을 바이트로 씁니다. 서명 글은 서명한 꼴 그대로 싣는다(서명은 바이트가 아니라 `makeSigningPayload` 에 건다). */
        void makeBytes( vector<uint8>& outBytes ) const;
        /**
         * @brief `makeBytes` 가 쓴 바이트를 읽습니다. 다 맞을 때만 이 목록을 바꿉니다.
         * @return 머리 · 판이 다르거나, 바이트가 모자라거나 남거나, from 과 to 가 같거나, 팩 이름이 폴더를 벗어나거나, 서명 글의 꼴이 틀리면(`validateSignatureText`) 이유를 남기고 false 입니다.
         */
        [[nodiscard]] bool readFromBytes( const uint8* pData, size_t byteCount, string_view sourceLabel );

        /**
         * @brief 설치된 빌드 @p installedBuild 에서 시작해 이어지는 모든 패치의 순서와 마지막 빌드를 정합니다. 목록이 비어 있으면 빈 순서이고 마지막 빌드는 설치된 빌드입니다.
         * @details 갈림(한 빌드에서 시작하는 패치가 둘 이상) · 고리 · 설치된 빌드에서 닿지 않는 패치(사슬 밖에 남음)는 오류를 남기고 false 다 — 닿지 않는 패치를 조용히 버리지 않는다.
         */
        [[nodiscard]] static bool orderChainToLatest( string_view installedBuild, const vector<PackPatchManifest>& listManifest, vector<size_t>& outListOrder, string& outLatestBuild );

        /**
         * @brief 색인 요약과 서명 글의 꼴을 봅니다. 둘이 함께 있거나 함께 없어야 하고, 있으면 소문자 16 진 64 자 · 128 자여야 합니다. 목록을 읽을 때(`readFromBytes`) 부른다.
         * @param sourceName 오류에 적을 이름(파일 경로)입니다.
         */
        [[nodiscard]] bool validateSignatureText( string_view sourceName ) const;

        /**
         * @brief 서명이 거는 글입니다 — 빌드 · 팩 이름 · 팩 해시 · 지운 경로의 수와 목록(줄 단위, 목록 순서 그대로). 서명하는 쪽과 확인하는 쪽이 같은 함수를 쓴다.
         * @details 줄바꿈이 든 값은 필드 경계를 흐리므로 `signManifest` · `verifyManifest` 가 먼저 거절한다.
         */
        static string makeSigningPayload( const PackPatchManifest& manifest );

        /**
         * @brief 패치 팩의 색인 요약(@p indexDigest — 쓰기가 센 `PackWriteResult::_indexDigest`)을 목록에 적고 목록 내용에 ES256 으로 서명합니다.
         * @param privateKeyPem 개인 키(PKCS#8 PEM) — 저장소에 두지 않고 부르는 쪽이 저장소 밖 파일에서 읽어 넘긴다.
         * @return 줄바꿈이 든 필드가 있거나 · 서명에 실패하면 이유를 남기고 false 입니다. 팩 바이트를 받지 않는다 — 통째 읽기를 형식으로 막는다.
         */
        [[nodiscard]] static bool sign( INetSecurityProvider& provider, string_view privateKeyPem, const PackDigest& indexDigest, PackPatchManifest& inOutManifest );

        /**
         * @brief 목록의 서명을 확인하고 그 팩을 열 신뢰(서명된 색인 요약과 제공자)를 줍니다. 팩 바이트는 읽지 않는다. 색인은 마운트가 여는 핸들로 견준다.
         * @return 서명이 없거나 · 요약 · 서명 글이 틀렸거나 · 서명이 안 맞거나 · 공개 키가 ES256 이 아니면 이유를 남기고 nullopt 입니다.
         * @param sourceName 오류에 적을 이름(목록 파일 경로)입니다.
         */
        [[nodiscard]] static optional<PackIndexTrust> verify( INetSecurityProvider& provider, const NetPublicKey& publicKey, const PackPatchManifest& manifest, string_view sourceName );
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 패치 목록의 서명을 마운트 전에 확인할 신뢰 설정입니다. 공개 키는 비밀이 아니고, 개인 키는 이 구조체 어디에도 들어오지 않습니다(서명은 만드는 쪽이 따로 한다).
     * @details 암호 제공자(OpenSSL)는 GameFramework 에 있어 Engine 이 모른다 — 제공자는 부르는 쪽이 넘기고 `PackManager::setPatchTrust` 가 담는다. 제공자는 마운트가 끝날 때까지 산다.
     *
     *          `resolve` 가 이 값을 기동 앞에서 만든다 — 엔진 설정의 공개 키와 암호 제공자를 묶는다.
     *          암호 제공자(OpenSSL)는 GameFramework 에 있어 Engine 은 링크하지 않는다. GameFramework 가 그 제공자를 모듈 서브시스템으로 프로세스 범위에 공개하고
     *          (`SW_MODULE_SUBSYSTEM( Process, OpenSSLNetSecuritySubsystem, INetSecurityProvider )`), 엔진은 인터페이스 타입으로 찾는다(`engine::findSubsystem<INetSecurityProvider>()`)
     *          — 함수 칸을 두고 높은 층이 채우던 길(언리얼 IModularFeatures 의 구현 등록과 같은 자리)을 범위 조회 하나로 바꿨다. 시작 마운트(`AssetManager::mountStartupPacks`)와
     *          패치 만들기(`-make-patch`)가 모두 같은 조회로 제공자를 받는다 — 게임 인스턴스가 서기 전이어도 닿는다(모듈 라이브러리는 에셋 마운트보다 먼저 올라온다).
     *          - 공개 키는 엔진 설정(`EngineConfig::_patchTrustPublicKeyXHex` · `Y`, ES256 P-256 의 x · y 각 64 자리 16 진)이다. 서명을 요구할지는 키가 아니라
     *          `EngineConfig::_patchSignaturePolicy` 가 정한다(스팀처럼 스토어가 무결성을 맡는 채널은 `Unsigned`). `Signed` 인데 키가 비었거나 형식이 틀리면 오류다.
     *          - 서명을 요구하는데 공개된 제공자가 없으면 오류로 멈춘다 — 서명을 못 보는 채로 패치를 올리는 폴백은 없다.
     *          - 개인 키는 이 설정에 없다 — 서명하는 쪽만 `-patch-sign-key <PEM 경로>` 로 저장소 밖 파일에서 읽는다(`PackPatchBuilder`).
     */
    class SW_API PackPatchTrust
    {
    public:
        /** @brief 제공자는 참조로 받는다. 제공자 없는 신뢰는 만들 수 없고, "서명을 보지 않음" 은 `optional<PackPatchTrust>` 의 nullopt 하나다. */
        PackPatchTrust( INetSecurityProvider& provider, NetPublicKey publicKey )
            : _pProvider{ &provider }
            , _publicKey{ std::move( publicKey ) }
        {
        }

        INetSecurityProvider& getProvider() const { return *_pProvider; }
        const NetPublicKey&   getPublicKey() const { return _publicKey; }

        /**
         * @brief 공개 키 좌표 @p publicKeyXHex · @p publicKeyYHex(엔진 설정 값)와 공개된 암호 제공자로 신뢰 설정을 만듭니다.
         * @return 좌표가 64 자리 16 진이 아니거나(빈 값 포함) 공개된 제공자가 없으면 이유를 남기고 nullopt 입니다. 부르는 쪽은 서명을 요구하는 채널(`Signed`)에서만 부르고 nullopt 이면 기동을 멈춘다.
         * @details 설정 값은 부르는 쪽이 넘긴다. 콘텐츠 층이 설정 형식을 읽으면 설정 ↔ 콘텐츠가 서로 include 한다(언리얼 PakFile 도 키를 인자로 받는다).
         */
        [[nodiscard]] static optional<PackPatchTrust> resolve( string_view publicKeyXHex, string_view publicKeyYHex );

    private:
        INetSecurityProvider* _pProvider; ///< null 이 아니다. 참조 대신 포인터인 까닭은 대입(`PatchTrustState` 사본)뿐이다
        NetPublicKey          _publicKey; ///< ES256(P-256) 공개 키
    };
} // namespace sw
