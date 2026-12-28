NAME = 42sh
BUILD_DIR = build
CPPFLAGS += -Iinclude -D_POSIX_C_SOURCE=200809L
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -Wpedantic -O2
SOURCES = src/main.c src/vars.c src/lexer.c src/parser.c src/expand.c src/exec.c
OBJECTS = $(patsubst src/%.c,$(BUILD_DIR)/%.o,$(SOURCES))

.PHONY: all clean fclean re test sanitize

all: $(NAME)

$(NAME): $(OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $(OBJECTS) $(LDLIBS)

$(BUILD_DIR)/%.o: src/%.c
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

-include $(OBJECTS:.o=.d)

$(BUILD_DIR)/test-syntax: tests/syntax.c src/lexer.c src/parser.c include/shell.h
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ tests/syntax.c

$(BUILD_DIR)/test-vars: tests/vars.c $(BUILD_DIR)/vars.o
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ tests/vars.c $(BUILD_DIR)/vars.o

test: $(NAME) $(BUILD_DIR)/test-vars $(BUILD_DIR)/test-syntax
	./$(BUILD_DIR)/test-vars
	./$(BUILD_DIR)/test-syntax
	sh tests/smoke.sh ./$(NAME)
	sh tests/runtime.sh ./$(NAME)

sanitize:
	$(MAKE) BUILD_DIR=build/sanitize NAME=build/sanitize/42sh CFLAGS="-std=c11 -Wall -Wextra -Werror -Wpedantic -g -O1 -fsanitize=address,undefined" LDFLAGS="-fsanitize=address,undefined" test

clean:
	rm -rf build

fclean: clean
	rm -f $(NAME)

re:
	$(MAKE) fclean
	$(MAKE) all
