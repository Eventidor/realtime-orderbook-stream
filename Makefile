CXX      := g++
CXXFLAGS := -std=c++20 -O3 -march=native -Wall -Wextra -Wpedantic
DBGFLAGS := -std=c++20 -O1 -g -fsanitize=address,undefined -Wall -Wextra
LDFLAGS  := -lssl -lcrypto -lpthread

TARGET   := realtimelob
SRCS     := src/order_book.cpp src/ws_feed.cpp
HDRS     := src/order_book.hpp
OBJS     := $(SRCS:.cpp=.o)

# Default runtime parameters (override via CLI: make run SYMBOL=ETHUSDT CCY=USD LIMIT=50 OUT=eth.csv)
SYMBOL   ?= BTCUSDT
CCY      ?= INR
LIMIT    ?= 100
OUT      ?= stocktest.csv

.PHONY: all debug run clean

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CXX) $(CXXFLAGS) $(OBJS) -o $(TARGET) $(LDFLAGS)

%.o: %.cpp $(HDRS)
	$(CXX) $(CXXFLAGS) -c $< -o $@

debug:
	$(CXX) $(DBGFLAGS) $(SRCS) -o $(TARGET)_debug $(LDFLAGS)

run: $(TARGET)
	./$(TARGET) $(SYMBOL) $(CCY) $(LIMIT) $(OUT)

clean:
	rm -f $(OBJS) $(TARGET) $(TARGET)_debug
