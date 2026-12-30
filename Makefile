NAME = 42sh
BUILD_DIR = build
CPPFLAGS += -Iinclude -D_POSIX_C_SOURCE=200809L
ifeq ($(shell uname -s),Darwin)
READLINE_PREFIX ?= $(shell brew --prefix readline 2>/dev/null)
ifneq ($(READLINE_PREFIX),)
CPPFLAGS += -I$(READLINE_PREFIX)/include
READLINE_LDFLAGS = -L$(READLINE_PREFIX)/lib
endif
endif
LDLIBS += -lreadline
CFLAGS ?= -std=c11 -Wall -Wextra -Werror -Wpedantic -O2
SOURCES = src/main.c src/vars.c src/lexer.c src/parser.c src/expand.c src/arithmetic.c src/exec.c src/pipeline.c src/redir.c src/heredoc.c src/editor.c src/builtins.c src/jobs.c src/test_builtin.c src/input.c src/substitute.c src/procsub.c src/history.c src/alias.c src/hash.c src/completion.c src/candidates.c src/manual.c src/arguments.c src/position.c src/function.c src/compound.c src/read.c src/getopts.c src/script.c src/command.c src/signals.c src/trap.c src/kill.c src/options.c src/pathname.c src/prompt.c src/startup.c src/quote.c src/fatal_signal.c src/process_builtins.c
OBJECTS = $(patsubst src/%.c,$(BUILD_DIR)/%.o,$(SOURCES))

.PHONY: all clean fclean re test test-fds test-pty sanitize

all: $(NAME)

$(NAME): $(OBJECTS)
	$(CC) $(LDFLAGS) -o $@ $(OBJECTS) $(READLINE_LDFLAGS) $(LDLIBS)

$(BUILD_DIR)/%.o: src/%.c
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

-include $(OBJECTS:.o=.d)

$(BUILD_DIR)/test-syntax: tests/syntax.c src/lexer.c src/parser.c include/shell.h include/heredoc.h include/position.h $(BUILD_DIR)/heredoc.o $(BUILD_DIR)/quote.o $(BUILD_DIR)/position.o
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ tests/syntax.c $(BUILD_DIR)/heredoc.o $(BUILD_DIR)/quote.o $(BUILD_DIR)/position.o

$(BUILD_DIR)/test-vars: tests/vars.c $(BUILD_DIR)/vars.o
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ tests/vars.c $(BUILD_DIR)/vars.o

$(BUILD_DIR)/test-redir: tests/redir.c $(filter-out $(BUILD_DIR)/main.o,$(OBJECTS))
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(READLINE_LDFLAGS) $(LDLIBS)

$(BUILD_DIR)/test-jobs: tests/jobs.c $(BUILD_DIR)/jobs.o $(BUILD_DIR)/fatal_signal.o
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $^

$(BUILD_DIR)/test-history: tests/history.c $(BUILD_DIR)/history.o $(BUILD_DIR)/vars.o
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ tests/history.c $(BUILD_DIR)/history.o $(BUILD_DIR)/vars.o $(READLINE_LDFLAGS) $(LDLIBS)

# The test includes src/expand.c to count and fail its allocations.
$(BUILD_DIR)/test-expansion: tests/expansion.c src/expand.c include/expansion.h include/heredoc.h include/procsub.h include/shell.h $(BUILD_DIR)/vars.o $(BUILD_DIR)/lexer.o $(BUILD_DIR)/arithmetic.o $(BUILD_DIR)/alias.o $(BUILD_DIR)/position.o $(BUILD_DIR)/function.o $(BUILD_DIR)/parser.o $(BUILD_DIR)/procsub.o $(BUILD_DIR)/pathname.o $(BUILD_DIR)/jobs.o $(BUILD_DIR)/fatal_signal.o $(BUILD_DIR)/heredoc.o $(BUILD_DIR)/quote.o
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ tests/expansion.c $(BUILD_DIR)/vars.o $(BUILD_DIR)/lexer.o $(BUILD_DIR)/arithmetic.o $(BUILD_DIR)/alias.o $(BUILD_DIR)/position.o $(BUILD_DIR)/function.o $(BUILD_DIR)/parser.o $(BUILD_DIR)/procsub.o $(BUILD_DIR)/pathname.o $(BUILD_DIR)/jobs.o $(BUILD_DIR)/fatal_signal.o $(BUILD_DIR)/heredoc.o $(BUILD_DIR)/quote.o

$(BUILD_DIR)/test-arithmetic: tests/arithmetic.c include/arithmetic.h include/shell.h $(BUILD_DIR)/vars.o $(BUILD_DIR)/arithmetic.o
	$(CC) $(CPPFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ tests/arithmetic.c $(BUILD_DIR)/vars.o $(BUILD_DIR)/arithmetic.o

# The tests know the prompts of a shell without these.
unexport PS1 PS2 PS4 ENV

test: $(NAME) $(BUILD_DIR)/test-vars $(BUILD_DIR)/test-syntax $(BUILD_DIR)/test-redir $(BUILD_DIR)/test-expansion $(BUILD_DIR)/test-arithmetic $(BUILD_DIR)/test-jobs $(BUILD_DIR)/test-history
	./$(BUILD_DIR)/test-vars
	./$(BUILD_DIR)/test-syntax
	./$(BUILD_DIR)/test-expansion $(BUILD_DIR)/expansion-fixture
	sh tests/smoke.sh ./$(NAME)
	sh tests/runtime.sh ./$(NAME)
	sh tests/pipeline.sh ./$(NAME)
	$(BUILD_DIR)/test-redir
	sh tests/redirections.sh ./$(NAME)
	sh tests/builtins.sh ./$(NAME)
	sh tests/expansion.sh ./$(NAME) $(BUILD_DIR)/expansion-fixture
	sh tests/arithmetic.sh ./$(NAME) $(BUILD_DIR)
	$(BUILD_DIR)/test-arithmetic
	sh tests/test_builtin.sh ./$(NAME)
	sh tests/groups.sh ./$(NAME)
	sh tests/procsub.sh ./$(NAME)
	sh tests/alias.sh ./$(NAME)
	sh tests/hash.sh ./$(NAME)
	sh tests/scripting.sh ./$(NAME)
	sh tests/read.sh ./$(NAME)
	sh tests/eval.sh ./$(NAME)
	sh tests/trap.sh ./$(NAME)
	sh tests/options.sh ./$(NAME)
	sh tests/posix.sh ./$(NAME)
	sh tests/startup.sh ./$(NAME)
	$(BUILD_DIR)/test-jobs
	./$(BUILD_DIR)/test-history $(BUILD_DIR)/history-fixture

test-fds: $(NAME)
	python3 tests/fd_pressure.py ./$(NAME)
	python3 tests/procsub_fds.py ./$(NAME)
	python3 tests/pipeline_setup.py ./$(NAME)

test-pty: $(NAME)
	python3 tests/editor_pty.py ./$(NAME)
	python3 tests/jobs_pty.py ./$(NAME)
	python3 tests/idle_jobs_pty.py ./$(NAME)
	python3 tests/procsub_pty.py ./$(NAME)
	python3 tests/wait_pty.py ./$(NAME)
	python3 tests/heredoc_pty.py ./$(NAME)
	python3 tests/history_pty.py ./$(NAME)
	python3 tests/alias_pty.py ./$(NAME)
	python3 tests/scripting_pty.py ./$(NAME)
	python3 tests/completion_pty.py ./$(NAME)
	python3 tests/arguments_pty.py ./$(NAME)
	python3 tests/modes_pty.py ./$(NAME)
	python3 tests/prompt_pty.py ./$(NAME)
	python3 tests/hangup_pty.py ./$(NAME)
	python3 tests/terminal_pty.py ./$(NAME)
	python3 tests/ending_signal_pty.py ./$(NAME)

sanitize:
	$(MAKE) BUILD_DIR=build/sanitize NAME=build/sanitize/42sh CFLAGS="-std=c11 -Wall -Wextra -Werror -Wpedantic -g -O1 -fsanitize=address,undefined" LDFLAGS="-fsanitize=address,undefined" test

clean:
	rm -rf build

fclean: clean
	rm -f $(NAME)

re:
	$(MAKE) fclean
	$(MAKE) all
