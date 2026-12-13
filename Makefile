# 1. 컴파일러 설정
CXX      = g++

# 2. ⭐ [핵심 보정] 헤더 위치와 링크 옵션을 분리하여 빌드 파이프라인 정렬
# CXXFLAGS: 컴파일할 때 헤더(.h) 경로를 알려주는 역할
CXXFLAGS = -MMD -MP -Wall -O2 -std=c++17 `pkg-config --cflags opencv4 libcamera`

# LDFLAGS: 최종 빌드 시 라이브러리(.so)들을 묶어주는 역할
# ortp, bctoolbox: RTCP 라이브러리 (sudo apt install libortp-dev)
LDFLAGS  = `pkg-config --libs opencv4 libcamera` -lortp -lbctoolbox -lpthread

# 3. 타겟 이름 및 소스 파일 명세
TARGET   = rtsp_server
SRCS     = main.cpp rtsp_session.cpp rtsp_message.cpp stream.cpp camera.cpp rtp_relay.cpp rtcp.cpp net_util.cpp
OBJS     = $(SRCS:.cpp=.o)

# 4. 기본 빌드 규칙
all: $(TARGET)

# 최종 실행 파일 생성 규칙 (LDFLAGS 적용)
$(TARGET): $(OBJS)
	$(CXX) -o $(TARGET) $(OBJS) $(LDFLAGS)
	@echo "================================================="
	@echo " 🎉 RTSP 서버 빌드 성공! 실행 파일명: ./$(TARGET)"
	@echo "================================================="

# 소스 코드를 오브젝트 파일로 변환하는 규칙 (CXXFLAGS가 들어가서 헤더 에러 차단)
%.o: %.cpp
	$(CXX) $(CXXFLAGS) -c $< -o $@

# 5. 정리(Clean) 규칙
clean:
	rm -f $(OBJS) $(OBJS:.o=.d) $(TARGET)
	@echo " 🧹 생성된 오브젝트 파일과 실행 파일이 청소되었습니다."

# 단위 테스트: 카메라 없이 요청 해석과 RTCP 함수만 확인한다 (make test)
test: tests/test_message.cpp tests/test_rtcp.cpp rtsp_message.cpp rtsp_message.h rtcp.cpp rtcp.h config.h
	$(CXX) -Wall -std=c++17 -o tests/test_message tests/test_message.cpp rtsp_message.cpp
	$(CXX) -Wall -std=c++17 -fsanitize=address,undefined -o tests/test_rtcp tests/test_rtcp.cpp rtcp.cpp -lortp -lbctoolbox
	./tests/test_message
	./tests/test_rtcp

.PHONY: all clean test

# 헤더(.h)가 바뀌면 그 헤더를 쓰는 .cpp도 다시 컴파일한다 (-MMD가 만든 .d 파일에 의존 관계가 들어 있다)
-include $(OBJS:.o=.d)
