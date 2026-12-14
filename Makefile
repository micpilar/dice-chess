CXX ?= clang++
EMCXX ?= em++

.PHONY: test wasm clean

test:
	$(CXX) -O2 -std=c++17 -Wall -Wextra cpp/engine.cpp tests/test_engine.cpp -o tests/run_tests
	./tests/run_tests

selfplay:
	$(CXX) -O3 -std=c++17 cpp/engine.cpp cpp/selfplay.cpp -o tests/selfplay
	./tests/selfplay 8

wasm:
	mkdir -p public/wasm
	$(EMCXX) -O3 -std=c++17 -fwasm-exceptions -Wall cpp/engine.cpp -o public/wasm/ai.js \
		-sMODULARIZE=1 -sEXPORT_ES6=1 -sALLOW_MEMORY_GROWTH=1 \
		-sEXPORTED_FUNCTIONS=_dice_legal_moves,_dice_apply_move,_dice_search,_dice_evaluate,_dice_analyse,_dice_free_string,_malloc,_free \
		-sEXPORTED_RUNTIME_METHODS=UTF8ToString,stringToUTF8
	ls -lh public/wasm/

clean:
	rm -f tests/run_tests
	rm -rf public/wasm/ai.js public/wasm/ai.wasm
