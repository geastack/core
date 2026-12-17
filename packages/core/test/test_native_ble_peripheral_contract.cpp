// native-ble-peripheral-contract.ts against native_host_backends.cpp, which
// has no radio: the program runs once and prints what each call answered.
namespace gea::framework::graphics::generated { void ensureLinked() {} }
extern void __gea_top_level();

int main()
{
	__gea_top_level();
	return 0;
}
