/**
 * @file IFileServeMount.h
 * @brief 기동이 `-fileserve=<주소>` 로 팩 폴더를 PC 의 Fileserve 서버로 옮기는 창구입니다. 받는 소스 · 평문 전송 · 인자는 모두 DevTools(`Dev/Tools/Network/HTTP`)에 있다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"

namespace sw
{
    class AbsolutePath;
    class IContentFileSource;

    /**
     * @class IFileServeMount
     * @brief 기동이 `-fileserve=<주소>` 로 팩 폴더를 Fileserve 서버로 옮기는 창구입니다. 엔진이 서기 전(첫 팩을 읽기 전)에 부른다.
     * @details 구현(평문 전송 `PlainHTTPClient` 과 설정 읽기)은 DevTools 의 정적 등록 하나다. 배포는 DevTools 를 짓지 않아 창구가 없고 기동은 APK 팩만 읽는다.
     *          정적 등록이라 엔진 서비스 없이도 찾는다 — 기동(`AndroidMain`)은 개발 헤더를 보지 않는다.
     */
    class SW_API IFileServeMount
    {
    public:
        virtual ~IFileServeMount() = default;

        /**
         * @brief 명령줄(@p argc · @p argv, 끝은 nullptr)에 `-fileserve=<주소>` 가 있으면 팩 폴더를 그 서버로 옮기는 소스를 만듭니다. 없으면 nullptr 입니다.
         * @param appDataRoot 받은 파일의 거울을 둘 쓰기 가능한 앱 폴더입니다.
         * @details 주소 · 설정이 틀리면 멈춘다(APK 팩으로 대신하지 않는다). 소스는 부른 쪽이 앱이 도는 동안 쥔다.
         */
        [[nodiscard]] virtual unique_ptr<IContentFileSource> mount( int32 argc, utf8* argv[], const AbsolutePath& appDataRoot ) const = 0;

        /** @brief 걸린 창구입니다. 배포는 DevTools 가 없어 nullptr 이고, 개발 구성에서 창구가 없으면 멈춘다(`-fileserve` 를 조용히 무시하지 않는다). */
        [[nodiscard]] static const IFileServeMount* find();

        /** @brief DevTools 가 정적 객체로 창구를 겁니다(이미지에 하나). */
        using AutoRegister = SubscribeAutoRegister<IFileServeMount, const IFileServeMount*>;

    private:
        friend AutoRegister;

        /** @brief 창구를 걸고 그 걸기를 소유하는 구독을 돌려줍니다(정적 등록자가 든다). 이미 다른 창구가 걸려 있으면 공용 거절 로그를 남기고 빈 구독입니다. */
        [[nodiscard]] static Subscription subscribe( const IFileServeMount* pMount );
    };
} // namespace sw
