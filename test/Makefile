CFLAGS = -std=gnu11 -Wall -Wextra -O2 -Ifake -I../main

run: run.c ../main/nmea.c ../main/store.c
	$(CC) $(CFLAGS) $^ -o $@
	./run
