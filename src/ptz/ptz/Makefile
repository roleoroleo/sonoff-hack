OBJECTS = ptz.o config.o
HEADERS = ptz.h config.h motor.h
INCLUDE = -I./minilib
LIB-P = -lm
LIB-H = -L./minilib -lm -lhardware

all: libptz ptz_p ptz_h

ptz.o: ptz.c $(HEADERS)
	$(CC) $(INCLUDE) -c $< -fPIC -Os -o $@

config.o: config.c $(HEADERS)
	$(CC) $(INCLUDE) -c $< -fPIC -Os -o $@

motor.o: motor.c $(HEADERS)
	$(CC) $(INCLUDE) -c $< -fPIC -Os -o $@

motor_legacy.o: motor_legacy.c $(HEADERS)
	$(CC) $(INCLUDE) -c $< -fPIC -Os -o $@

ptz_p: $(OBJECTS) motor.o
	$(CC) $(OBJECTS) motor.o $(LIB-P) -fPIC -Os -o $@
	$(STRIP) $@

ptz_h: $(OBJECTS) motor_legacy.o libptz
	$(CC) $(OBJECTS) motor_legacy.o $(LIB-H) -fPIC -Os -o $@
	$(STRIP) $@

libptz:
	$(MAKE) -C minilib

.PHONY: clean

clean:
	rm -f ptz_p ptz_h
	rm -f $(OBJECTS) motor.o motor_legacy.o
	$(MAKE) -C minilib clean

distclean: clean
