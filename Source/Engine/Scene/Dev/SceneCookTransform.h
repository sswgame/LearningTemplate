/**
 * @file SceneCookTransform.h
 * @brief 씬 쿠킹이 문서를 굽기 전에 거는 변환과 그 곁 출력(씬마다 파일 하나)의 등록 목록입니다. 개발 전용 소스라 배포 구성은 짓지 않는다.
 * @details 쿠커(`SceneCooker`, DevTools)는 GameFramework 를 볼 수 없고 GameFramework 의 개발 모듈(GameFrameworkDev)은 DevTools 를 볼 수 없다. 둘 다 보는 층이 엔진이라 표를 여기 둔다.
 *          변환 하나는 두 함수다. 문서 고치기(`_pTransform`)는 씬 쿠킹 작업 안에서 정적 메시 묶기 뒤 · 엔티티 상태 굽기 앞에 돌아, 바뀐 엔티티도 바이너리 상태로 굽고 왕복 검증을 받는다.
 *          곁 출력 쓰기(`_pWrite`)는 씬마다 따로 도는 작업 하나(쿠킹 기록은 작업 하나에 출력 하나)이고, 원본 씬을 그 작업 안에서 읽으므로 씬 글이 바뀌면 다시 굽는다.
 *          두 함수는 같은 출력 id 로만 만난다(HLOD 메시 쿠커와 같은 꼴). 언리얼 쿠커의 `PreSave` 에서 에디터 전용 액터를 런타임 형으로 바꾸는 자리와 같다.
 */
#pragma once
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/Types.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Registry/RegistrationList.h"

namespace sw
{
    struct SceneDocument;
    struct SceneEngineSubsystems;

    /** @brief 곁 출력 쓰기의 결과입니다. */
    enum class SceneCookOutputResult : uint8
    {
        Written, ///< 출력 파일을 썼다
        Skipped, ///< 이 씬에는 바꿀 것이 없다(출력이 없다)
        Failed,  ///< 쓰지 못했다(이유는 쓰는 쪽이 오류로 남긴다)
    };

    /**
     * @brief 씬 쿠킹 변환 하나와, 올라온 변환 목록(static)입니다. 항목은 올린 모듈이 소유합니다.
     * @details 목록은 쿠킹 스레드 · 모듈 로더에서 부른다. 쿠커는 올린 순서가 아니라 이름 순으로 돌린다(쿠킹 결과가 모듈 로드 순서에 달리지 않게).
     */
    struct SW_API SceneCookTransform
    {
        /** @brief 문서를 고칩니다. 곁 출력을 가리킬 때는 @p outputID(쿠킹 폴더 기준)를 적는다. 고칠 수 없으면 오류를 남기고 false 이며 쿠킹이 실패한다. */
        using TransformFunction = bool ( * )( SceneDocument& inoutDoc, string_view outputID );
        /** @brief 원본 씬 @p scenePath 를 읽어 곁 출력을 @p outputPath 에 씁니다. 작업 안에서 부르므로 읽은 것이 모두 그 작업의 입력이다. */
        using WriteFunction = SceneCookOutputResult ( * )( const SceneEngineSubsystems& services, const AbsolutePath& scenePath, const AbsolutePath& outputPath );

        string            _name;         ///< 쿠킹 작업 이름이자 코드 지문 입력 목록(`Config/Dev/CookCodeInputs.json`)의 키
        string            _outputSuffix; ///< 쿠킹한 씬(`<씬>.scene.bin`) 옆 곁 출력의 꼬리(예: `.road.mesh`)
        TransformFunction _pTransform{ nullptr };
        WriteFunction     _pWrite{ nullptr };

        /** @brief 쿠킹한 씬 경로 @p cookedScenePath(`*.scene.bin`) 옆 이 변환의 곁 출력 id 입니다. 쿠킹한 씬 경로가 아니면 빈 글입니다. */
        string makeOutputID( string_view cookedScenePath ) const;

        /** @brief 변환을 올립니다. 이름 · 꼬리 · 함수가 비었거나 같은 이름의 다른 항목이 있으면 오류를 남기고 false 입니다. 목록은 @p transform 의 주소를 쥔다. */
        [[nodiscard]] static bool registerTransform( const SceneCookTransform& transform );
        /** @brief 올린 그 항목을 뺍니다. 없으면 false 입니다. */
        static bool unregisterTransform( const SceneCookTransform& transform );
        /** @brief 올라온 변환입니다(이름 순). */
        static const vector<const SceneCookTransform*>& getTransforms();
        /** @brief 이름으로 찾습니다. 없으면 nullptr 입니다. */
        static const SceneCookTransform* findTransform( string_view name );
    };
} // namespace sw

namespace sw
{
    /** @class SceneCookTransformRegistrar @brief 변환 하나를 모듈이 로드된 동안 목록에 올리는 정적 등록자입니다(그 변환의 .cpp 에 하나). 항목을 제가 든다. */
    class SceneCookTransformRegistrar
    {
    public:
        SceneCookTransformRegistrar( const utf8* pName, const utf8* pOutputSuffix, SceneCookTransform::TransformFunction pTransform, SceneCookTransform::WriteFunction pWrite,
                                     SourceLocation site = SourceLocation::current() )
            : _transform{ string( pName ), string( pOutputSuffix ), pTransform, pWrite }
            , _registrar{ &_transform, &SceneCookTransformRegistrar::add, &SceneCookTransformRegistrar::remove, site }
        {
        }

        SceneCookTransformRegistrar( const SceneCookTransformRegistrar& )            = delete;
        SceneCookTransformRegistrar& operator=( const SceneCookTransformRegistrar& ) = delete;

    private:
        [[nodiscard]] static bool add( const SceneCookTransform* pTransform ) { return SceneCookTransform::registerTransform( *pTransform ); }
        static void               remove( const SceneCookTransform* pTransform ) { (void)SceneCookTransform::unregisterTransform( *pTransform ); }

        SceneCookTransform                         _transform; ///< 목록에 오르는 줄(이 등록자와 수명이 같다)
        StaticRegistrar<const SceneCookTransform*> _registrar; ///< 줄 다음에 만들어 줄보다 먼저 사라진다
    };
} // namespace sw
