// TB6612FNG custom chip test: two motor chips, every driver state.
//
//  IN1 IN2 PWM   result
//   H   L   H    forward (CW)
//   L   H   H    reverse (CCW)
//   H   H   x    short brake (both outputs LOW)
//   x   x   L    short brake (while IN1 != IN2)
//   L   L   H    stop (outputs off, motor coasts)
//  STBY = L      standby (everything off)

const int STBY = 2;
const int PWMA = 5, AIN1 = 4, AIN2 = 7;
const int PWMB = 6, BIN1 = 8, BIN2 = 9;

struct Channel { int pwm, in1, in2; const char *name; };
const Channel A = { PWMA, AIN1, AIN2, "A" };
const Channel B = { PWMB, BIN1, BIN2, "B" };

// speed -255..255: sign = direction, 0 = short brake
void drive(const Channel &ch, int speed) {
  speed = constrain(speed, -255, 255);
  digitalWrite(ch.in1, speed > 0 ? HIGH : LOW);
  digitalWrite(ch.in2, speed < 0 ? HIGH : LOW);
  if (speed == 0) {                   // IN1 = IN2 = H: short brake
    digitalWrite(ch.in1, HIGH);
    digitalWrite(ch.in2, HIGH);
  }
  analogWrite(ch.pwm, abs(speed));
}

void brake(const Channel &ch) { drive(ch, 0); }

void coast(const Channel &ch) {       // IN1 = IN2 = L: outputs off
  digitalWrite(ch.in1, LOW);
  digitalWrite(ch.in2, LOW);
  analogWrite(ch.pwm, 255);
}

void step(const char *what) {
  Serial.println(what);
  delay(2000);
}

void setup() {
  Serial.begin(115200);
  pinMode(STBY, OUTPUT);
  const int outputs[] = { PWMA, AIN1, AIN2, PWMB, BIN1, BIN2 };
  for (int p : outputs) pinMode(p, OUTPUT);
  Serial.println("TB6612FNG test");
}

void loop() {
  digitalWrite(STBY, HIGH);

  drive(A, 255);   drive(B, -128);  step("A forward 100 %, B reverse 50 %");
  drive(A, 64);    drive(B, -255);  step("A forward 25 %,  B reverse 100 %");
  drive(A, -192);  drive(B, 192);   step("A reverse 75 %,  B forward 75 %");
  brake(A);        brake(B);        step("both short brake");
  drive(A, 255);   drive(B, 255);   step("both forward 100 %");
  coast(A);        coast(B);        step("both stop (coast)");
  drive(A, 128);   drive(B, -128);  step("A forward 50 %,  B reverse 50 %");
  digitalWrite(STBY, LOW);          step("standby");
}
