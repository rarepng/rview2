#pragma once

namespace model_manager {
	struct rinst;
}

namespace face {
	void drive(const model_manager::rinst& r, float dt, bool mirror);
}
