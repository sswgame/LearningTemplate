/**
 * @file ModAllowList.h
 * @brief 서버 운영자가 허락한 모드 목록(id · 판 · 팩 내용 해시)입니다. 서버는 이 목록에 정확히 맞는 모드만 켠다.
 * @details 팩의 CRC 는 손상 검사이고 패치 서명(`PackPatchTrust`)은 패치 사슬의 것이다 — 모드의 출처 신뢰는 운영자가 고른 내용 해시로 정한다(같은 id · 판의 다른 내용을 거절).
 *          클라이언트 대조는 같은 구성 해시로 한다(넷 세션이 `getContentConfigHash` 를 와이어 버전에 섞는다 — 다르면 핸드셰이크가 갈린다).
 *
 *          <ModAllowList>
 *              <Mod id="demo_lantern" version="1.0.0" contentHash="<SHA-256 64 자리, 서버의 mod.status 가 적는 값>"/>
 *          </ModAllowList>
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"

#include "Game/Framework/Kits/Feature/Content/ModSupport/ModSetDigest.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class ValidationContext;
    class XMLNode;

    /** @struct ModAllowEntryDef @brief `<Mod>` 한 줄의 스키마입니다. */
    REFLECT()
    struct SW_KIT_API ModAllowEntryDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _id;
        PROPERTY( Required )
        string _version; ///< `major.minor.patch`
        PROPERTY( Required )
        string _contentHash; ///< 팩 내용 요약(SHA-256, 16 진수 64 자리)
    };

    /**
     * @struct ModAllowList
     * @brief 허락한 모드 목록입니다. 빈 목록은 모드를 하나도 허락하지 않는다.
     */
    REFLECT( DevReflect )
    struct SW_KIT_API ModAllowList
    {
        REFLECT_BODY( DevReflect );
        static constexpr const utf8* kRootElement = "ModAllowList";
        /** @brief 전용 서버가 모드 설치 폴더에서 읽는 목록 파일 이름입니다(`ModSession::applyForGame`). 설치 폴더 쓰기 권한이 곧 운영자다. */
        static constexpr const utf8* kFileName = "allowlist.xml";

        vector<ModDigestEntry> _listEntry;

        /** @brief 목록 파일 @p path 를 읽습니다. 없거나 읽지 못하거나 글이 틀리면 이유를 오류로 남기고 false 입니다(없는 목록을 빈 목록 · 열린 목록으로 접지 않는다). */
        [[nodiscard]] static bool loadFile( const AbsolutePath& path, ModAllowList& outList );

        /** @brief 구성 @p digest 의 모든 모드가 id · 판 · 내용 해시까지 목록에 있으면 true 입니다. 아니면 첫 모드의 이유를 오류로 남기고 false 입니다. */
        [[nodiscard]] bool validateDigest( const ModSetDigest& digest ) const;

    private:
        /** @brief `<Mod>` 한 줄을 읽습니다(카탈로그 표의 손 읽기, `parseXMLText`). */
        [[nodiscard]] bool readMod( const XMLNode& node, ValidationContext& context );
        /** @brief 목록 글을 읽습니다. 모르는 원소 · 빠진 칸 · 틀린 id · 판 · 해시(16 진수 64 자리) · 같은 id 두 번이면 이유를 오류로 남기고 false 입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool parseXMLText( string_view text, string_view sourceName, ModAllowList& outList );
    };
} // namespace sw
