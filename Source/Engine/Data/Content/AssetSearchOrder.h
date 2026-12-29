/**
 * @file AssetSearchOrder.h
 * @brief 같은 상대 경로가 여러 도메인에 있을 때 이기는 차례입니다. 정본은 설정 목록 하나(`EngineConfig._assetSearch._listAssetSearchPriority`)이고, 낱개 파일 검색과 팩 마운트가 함께 따른다.
 * @details 낱개 파일은 `AssetPaths` 가 목록 차례로 폴더를 보고, 팩은 쿠커가 이 형식으로 낸 우선순위를 팩 헤더(`PackHeader::_mountPriority`)에 적는다.
 *          차례를 두 곳에 적으면 소스 구성과 배포본이 다른 파일을 읽는다(언리얼 pak 마운트 순서도 경로 규칙 한 곳 `GetPakOrderFromPakFilePath` 이 정한다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

namespace sw
{
    /** @brief 검색 목록 하나의 차례입니다. `make` 를 지난 목록만 든다. */
    class SW_API AssetSearchOrder
    {
    public:
        /** @brief 목록 한 칸의 팩 우선순위 폭입니다. 패치 · 모드 팩도 이 폭으로 한 칸씩 올라선다(`PackManager` · `ModSession`). */
        static constexpr int32 kStep = 1000;

        /**
         * @brief 앞이 이기는 도메인 목록 @p listDomain 으로 차례를 만듭니다.
         * @return 목록이 비었거나, 같은 도메인을 두 번 적었거나, 콘텐츠 도메인이 아닌 이름(`AssetPaths::isSearchDomain`)이면 오류입니다.
         */
        [[nodiscard]] static expected<AssetSearchOrder> make( const vector<string>& listDomain );

        /** @brief 도메인 @p domain 의 팩 우선순위(앞일수록 크고 0 보다 크다)입니다. DLC(`dlc/<이름>`)는 `dlc` 칸이다. 목록에 없으면 없음입니다. */
        [[nodiscard]] optional<int32> findPriority( string_view domain ) const;

    private:
        explicit AssetSearchOrder( vector<string> listDomain );

    private:
        vector<string> _listDomain;
    };
} // namespace sw
