NAME = 42sh
CPPFLAGS += -Iinclude -D_POSIX_C_SOURCE=200809L
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -Wpedantic -O2
SOURCES = src/main.c src/vars.c src/lexer.c src/parser.c src/expand.c src/exec.c src/pipeline.c
OBJECTS = $(patsubst src/%.c,build/%.o,$(SOURCES))

.PHONY: all clean fclean re test test-fds sanitize

all: $(NAME)

$(NAME): $(OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $(OBJECTS) $(LDLIBS)

build/%.o: src/%.c
	@mkdir -p build
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

-include $(OBJECTS:.o=.d)

build/test-syntax: tests/syntax.c src/lexer.c src/parser.c include/shell.h
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ tests/syntax.c

build/test-vars: tests/vars.c build/vars.o
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ tests/vars.c build/vars.o

test: $(NAME) build/test-vars build/test-syntax
	./build/test-vars
	./build/test-syntax
	sh tests/smoke.sh ./$(NAME)
	sh tests/runtime.sh ./$(NAME)
	sh tests/pipeline.sh ./$(NAME)

test-fds: $(NAME)
	python3 tests/fd_pressure.py ./$(NAME)

sanitize:
	$(MAKE) fclean
	$(MAKE) CFLAGS="-std=c11 -Wall -Wextra -Werror -Wpedantic -g -O1 -fsanitize=address,undefined" LDFLAGS="-fsanitize=address,undefined" test

clean:
	rm -rf build

fclean: clean
	rm -f $(NAME)

re:
	$(MAKE) fclean
	$(MAKE) all
