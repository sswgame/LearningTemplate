# 설치하지 않은 glad 생성기를 실행합니다. 앞의 세 인자는 import 경로(glad · jinja2 · markupsafe 원본), 나머지는 glad 인자입니다.
# vcpkg 의 Windows 파이썬(embeddable)은 PYTHONPATH 를 읽지 않아 sys.path 에 직접 넣습니다.
import runpy
import sys

sys.path[:0] = sys.argv[1:4]
sys.argv = ["glad", *sys.argv[4:]]
runpy.run_module("glad", run_name="__main__")
