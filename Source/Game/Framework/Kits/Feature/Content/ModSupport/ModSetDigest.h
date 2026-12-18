/**
 * @file ModSetDigest.h
 * @brief 한 세션에 켠 모드 구성(마운트 순서의 id · 판 · 팩 내용 해시)과 그 구성 해시입니다. 서버 · 클라이언트 대조와 세이브 호환 확인이 이 값 하나를 본다.
 * @details 같은 모드 집합이면 요청 순서와 상관없이 같은 마운트 순서 · 같은 해시다(`ModResolver`). 모드가 없으면 빈 구성이고 해시는 0 이다 —
 *          모드 없는 실행의 와이어 버전 · 세이브는 그대로다(`foldWireVersion`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Engine/Content/Pack/PackHeader.h"

#include "Game/Framework/Kits/Feature/Content/ModSupport/ModManifest.h"

namespace sw
{
    /** @struct ModDigestEntry @brief 켠 모드 하나입니다. */
    struct ModDigestEntry
    {
        string        _id;
        ModuleVersion _version;
        PackDigest    _contentHash{}; ///< 마운트한 팩 파일 바이트의 SHA-256 요약(`ModSession::validatePack`) — 같은 판의 다른 내용을 가르고, 허용 목록이 출처를 이것으로 믿는다
    };

    /**
     * @struct ModSetDigest
     * @brief 켠 모드 구성입니다. 항목은 마운트 순서(낮은 우선순위 → 높은)다.
     */
    struct SW_KIT_API ModSetDigest
    {
        static constexpr size_t kHashTextLength = static_cast<size_t>( kPackDigestSize ) * 2; ///< 내용 해시 글(소문자 16 진수 64 자리, `HexUtil::encodeBytes`)
        /** @brief 바깥 글(세이브 머리)이 싣는 항목 수 상한입니다. 정책의 `maxModCount` 의 `Max` 와 같은 값이다(그보다 많이 켠 세이브는 없다). */
        static constexpr uint32 kMaxEntryCount = 256;

        vector<ModDigestEntry> _listEntry;
        uint64                 _configHash{ 0 }; ///< 항목 전체의 해시(`make`). 빈 구성은 0

        /** @brief 마운트 순서의 항목으로 구성과 해시를 만듭니다. */
        static ModSetDigest make( vector<ModDigestEntry> listEntry );

        /**
         * @brief 넷 와이어 버전에 이 구성을 섞습니다(`NetEndpointDesc::_wireVersion`). 빈 구성이면 @p wireVersion 그대로입니다.
         * @details 모드 구성이 다른 클라이언트는 핸드셰이크에서 `VersionMismatch` 로 갈린다 — 연결된 뒤에 어긋남을 찾지 않고 형식으로 막는다.
         *          언리얼이 콘텐츠 해시를 넷 버전에 섞는 자리(`FNetworkVersion::GetLocalNetworkVersionOverride`)와 같다(기억에 의존).
         */
        uint32 foldWireVersion( uint32 wireVersion ) const;

        /**
         * @brief @p other(상대 — 서버가 보낸 구성 · 세이브에 적힌 구성)와 다른 첫 곳을 사람이 읽는 글로 돌려줍니다. 같으면 빈 글입니다.
         * @details 핸드셰이크 거절은 이유를 싣지 않으므로, 서버 목록 · 로비가 받은 구성을 이 글로 보여 준다.
         */
        string describeDifference( const ModSetDigest& other ) const;

        /**
         * @brief 세이브에 적힌 구성 @p saved 를 지금 구성으로 읽어도 되면 true 입니다. 같은 모드의 판이 다르면 이유를 오류로 남기고 false 입니다.
         * @details 새로 켠 모드는 받는다(세이브에 없던 내용이 더해질 뿐이다). 꺼진 모드는 경고(`ModSetDigest.SaveModMissing`)를 남기고 받는다 — 그 내용은 이 판에서 빠지고
         *          게임이 없는 것으로 다룬다(상용 Bethesda Creation · Paradox · 마인크래프트와 같다). 조용히 비우지 않고 알린다.
         */
        [[nodiscard]] bool validateSaveCompatible( const ModSetDigest& saved ) const;

        /** @brief 세이브 · 로그에 적는 글입니다(`id@1.2.3#해시64자리;…`, 빈 구성은 빈 글). `parseText` 의 짝입니다. */
        string toText() const;
        /** @brief `toText` 의 글을 읽습니다. 꼴이 틀리거나, 항목이 `kMaxEntryCount` 를 넘거나, 같은 id 가 둘이면 이유를 오류로 남기고 false 입니다. */
        [[nodiscard]] static bool parseText( string_view text, ModSetDigest& outDigest );
        /**
         * @brief id · 판(`major.minor.patch`) · 내용 해시(16 진수 64 자리) 글로 항목 하나를 읽습니다. 하나라도 틀리면 false 이고 @p outEntry 는 그대로입니다.
         * @details 바깥 글을 읽는 두 곳(세이브 머리 `parseText`, 서버 허용 목록 `ModAllowList`)이 함께 쓴다. 이유는 부르는 쪽이 제 문맥으로 남긴다.
         */
        [[nodiscard]] static bool readEntry( string_view idText, string_view versionText, string_view contentHashText, ModDigestEntry& outEntry );

        /** @brief @p id 의 항목입니다. 없으면 nullptr 입니다. */
        const ModDigestEntry* findEntry( string_view id ) const;
    };
} // namespace sw
