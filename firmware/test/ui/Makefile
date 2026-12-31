UI = ../../components/ui
INC = -I$(UI) -I$(UI)/include -I../../components/hal/include -I../../components/ports/include \
      -I../../components/cloudbuster/include -I../../components/net/include \
      -I../../components/web/include
CFLAGS = -std=c11 -g -Wall -Wextra -Werror -fsanitize=address,undefined $(INC)
SRC = test_ui.c $(UI)/ui.c $(UI)/ui_core.c $(UI)/ui_model.c $(UI)/ui_draw.c $(UI)/ui_web.c

run: test_ui
	./test_ui

test_ui: $(SRC) $(wildcard $(UI)/*.h)
	cc $(CFLAGS) $(SRC) -lm -o $@

clean:
	rm -rf test_ui test_ui.dSYM
