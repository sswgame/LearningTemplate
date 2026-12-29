/**
 * @file ScopedAndroidJNI.h
 * @brief 엔진 스레드가 Java 를 부르는 한 범위입니다 — 스레드를 JVM 에 붙이고(스레드당 한 번, 스레드가 끝날 때 뗀다) 지역 참조 틀을 열며, 호출마다 예외를 확인합니다.
 * @details 부르는 곳마다 붙이기 · 떼기를 적으면 이미 붙은 스레드(Java 가 만든 스레드)를 `DetachCurrentThread` 가 끊고, 예외가 걸린 채 다음 JNI 를 부르면
 *          CheckJNI(디버그 APK)가 앱을 죽인다. 그래서 JNI 를 부르는 곳(창 · 클립보드 · 입력 뷰)은 모두 이 범위를 쓴다.
 *          이 범위의 호출 함수는 입력이 nullptr 이면 부르지 않고, 부른 뒤 예외가 있으면 지우고(logcat 에 스택) nullptr · 빈 값을 돌려준다 — 사슬로 이어 써도 예외 위에서 부르지 않는다.
 *          언리얼 `AndroidJavaEnv::GetJavaEnv`(스레드마다 한 번 붙이고 pthread 키 소멸자가 뗀다)와 `FJavaHelper` 자리다. 글 변환은 `AndroidJNIString`.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"

#include <jni.h>

namespace sw
{
    /** @class ScopedAndroidJNI @brief JNI 호출 한 범위입니다. 스택에만 둔다(스레드를 넘기지 않는다). */
    class ScopedAndroidJNI
    {
    public:
        /**
         * @brief 자주 부르는 시스템 클래스(전역 참조)와 그 메서드 ID 입니다. 언리얼 `FJavaWrapper::FindClassesAndMethods` 처럼 시작 때 한 번 찾는다(`cacheClassTable`).
         * @details jclass 는 지역 참조라 범위가 닫히면 무효여서 전역 참조로 쥔다. 메서드 ID 는 클래스가 내려가지 않는 동안 유효하고 부트 로더의 시스템 클래스는 내려가지 않는다
         *          (https://developer.android.com/training/articles/perf-jni#jclass,-jmethodid,-and-jfieldid). JavaVM 은 프로세스에 하나라 액티비티를 다시 만들어도 그대로 쓴다.
         *          못 찾은 칸은 nullptr 이고, 범위의 호출 함수는 nullptr 를 받으면 부르지 않는다. 앱 dex 클래스는 여기 두지 않는다(`loadAppClass`).
         */
        struct ClassTable
        {
            jclass    _context{ nullptr };
            jmethodID _contextGetSystemService{ nullptr };
            jmethodID _contextGetPackageName{ nullptr }; ///< 센서 관리자가 패키지 이름을 받는다
            jclass    _inputDevice{ nullptr };           ///< 패드 대조가 1 초마다 읽는다
            jmethodID _inputDeviceGetDeviceIds{ nullptr };
            jmethodID _inputDeviceGetDevice{ nullptr };
            jmethodID _inputDeviceGetSources{ nullptr };
            jclass    _keyEvent{ nullptr }; ///< 글자 입력이 키 이벤트마다 읽는다
            jmethodID _keyEventConstruct{ nullptr };
            jmethodID _keyEventGetUnicodeChar{ nullptr };
            jclass    _powerManager{ nullptr }; ///< 열 상태가 1 초마다 읽는다
            jmethodID _powerManagerGetCurrentThermalStatus{ nullptr };
            jmethodID _windowManagerGetDefaultDisplay{ nullptr }; ///< 화면 회전은 1 초마다 읽는다(자이로 축 맞춤)
            jmethodID _displayGetRotation{ nullptr };
        };

        /** @brief 지금 스레드의 JNIEnv 를 얻습니다(처음이면 붙인다). 앱(`AndroidWindow::getApplication`)이 없으면 `isValid` 가 false 다. */
        ScopedAndroidJNI();
        /** @brief 남은 예외를 지우고 지역 참조 틀을 닫습니다. 스레드는 떼지 않는다(스레드가 끝날 때 뗀다). */
        ~ScopedAndroidJNI();
        ScopedAndroidJNI( const ScopedAndroidJNI& )            = delete;
        ScopedAndroidJNI& operator=( const ScopedAndroidJNI& ) = delete;

        bool    isValid() const { return _pEnv != nullptr; }
        JNIEnv* getEnv() const { return _pEnv; }
        /** @brief 액티비티(`ANativeActivity::clazz`)입니다. */
        jobject getActivity() const { return _activity; }
        /** @brief 이 범위에서 예외가 한 번이라도 났으면 true 입니다(진단 로그용). */
        bool hadException() const { return _bHadException != 0; }

        /** @brief 예외가 있으면 지우고(logcat 에 스택) true 입니다. */
        bool takeException() const;

        /** @brief 시스템 클래스(`java/lang/String` 꼴)입니다. */
        jclass findClass( const utf8* pSlashName ) const;
        /**
         * @brief 클래스 표를 채웁니다. 앱을 정할 때(`AndroidWindow::setApplication`, android_main 스레드 — 다른 스레드가 서기 전) 부른다. 이미 채웠으면 아무것도 하지 않는다.
         * @details 전역 참조는 놓지 않는다(프로세스 수명). android_main 이 다시 돌아도 같은 표를 쓴다.
         */
        static void cacheClassTable();
        /** @brief 시작 때 찾은 클래스 표입니다. 채우기 전이면 모두 nullptr 다. */
        static const ClassTable& getClassTable();
        /**
         * @brief 액티비티의 시스템 서비스입니다(`Context.getSystemService( pServiceName )`). 못 얻으면 nullptr 입니다.
         * @param pServiceName `Context.*_SERVICE` 상수의 값("power" · "clipboard")이다. Java 컴파일 시점 상수라 앱 바이트코드에 박혀 바뀔 수 없어 필드를 읽지 않는다.
         */
        jobject getSystemService( const utf8* pServiceName ) const;
        /** @brief 앱 dex 의 클래스(`com.swengine.engine.SWInputView` 꼴)를 액티비티 클래스 로더로 찾습니다 — 붙인 네이티브 스레드의 `FindClass` 는 시스템 로더라 찾지 못한다. */
        jclass    loadAppClass( const utf8* pDottedName ) const;
        jclass    getObjectClass( jobject object ) const;
        jmethodID getMethod( jclass classObject, const utf8* pName, const utf8* pSignature ) const;
        jmethodID getStaticMethod( jclass classObject, const utf8* pName, const utf8* pSignature ) const;
        /** @brief UTF-8 글로 Java 글을 만듭니다(`AndroidJNIString::toJava` + 예외 확인). */
        jstring newString( string_view text ) const;

        template <typename... TArgs>
        jobject callObject( jobject object, jmethodID method, TArgs... args ) const
        {
            const bool bNoTarget = object == nullptr || method == nullptr;
            if ( _pEnv == nullptr || bNoTarget )
                return nullptr;
            const jobject result = _pEnv->CallObjectMethod( object, method, args... );
            return takeException() ? nullptr : result;
        }
        template <typename... TArgs>
        jobject callStaticObject( jclass classObject, jmethodID method, TArgs... args ) const
        {
            const bool bNoTarget = classObject == nullptr || method == nullptr;
            if ( _pEnv == nullptr || bNoTarget )
                return nullptr;
            const jobject result = _pEnv->CallStaticObjectMethod( classObject, method, args... );
            return takeException() ? nullptr : result;
        }
        template <typename... TArgs>
        jobject newObject( jclass classObject, jmethodID constructor, TArgs... args ) const
        {
            const bool bNoTarget = classObject == nullptr || constructor == nullptr;
            if ( _pEnv == nullptr || bNoTarget )
                return nullptr;
            const jobject result = _pEnv->NewObject( classObject, constructor, args... );
            return takeException() ? nullptr : result;
        }
        /** @brief int 를 돌려주는 메서드입니다. 못 불렀거나 예외면 빈 값이다. */
        template <typename... TArgs>
        optional<jint> callInt( jobject object, jmethodID method, TArgs... args ) const
        {
            const bool bNoTarget = object == nullptr || method == nullptr;
            if ( _pEnv == nullptr || bNoTarget )
                return nullopt;
            const jint result = _pEnv->CallIntMethod( object, method, args... );
            if ( takeException() )
                return nullopt;
            return result;
        }
        /** @brief 돌려주는 것이 없는 메서드입니다. 불렀고 예외가 없으면 true 다. */
        template <typename... TArgs>
        bool callVoid( jobject object, jmethodID method, TArgs... args ) const
        {
            const bool bNoTarget = object == nullptr || method == nullptr;
            if ( _pEnv == nullptr || bNoTarget )
                return false;
            _pEnv->CallVoidMethod( object, method, args... );
            return takeException() == false;
        }

    private:
        JNIEnv*                _pEnv;
        jobject                _activity;
        mutable uint8          _bHadException : 1;
        [[maybe_unused]] uint8 _reserved      : 7;
    };
} // namespace sw
