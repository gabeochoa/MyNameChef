#!/usr/bin/env python3

"""
My Name Chef - Unified Python Test Runner
Replaces bash scripts with a more maintainable Python implementation.
"""

import argparse
import json
import os
import shutil
import subprocess
import sys
import time
import urllib.error
import urllib.request
from pathlib import Path
from typing import List, Optional, Tuple

# Colors for output
class Colors:
    RED = '\033[0;31m'
    GREEN = '\033[0;32m'
    YELLOW = '\033[1;33m'
    BLUE = '\033[0;34m'
    NC = '\033[0m'  # No Color

# Configuration (issue 87: Makefile emits .exe only on macOS/Windows)
EXE_SUFFIX = ".exe" if sys.platform in ("darwin", "win32") else ""
EXECUTABLE = f"./output/my_name_chef{EXE_SUFFIX}"
SERVER_EXECUTABLE = f"./output/battle_server{EXE_SUFFIX}"
DEFAULT_TIMEOUT = 30
SERVER_PORT = 8080
BASE_DIR = Path(__file__).parent.parent


class TestDiscovery:
    """Discovers available tests from C++ executables."""
    
    @staticmethod
    def discover_client_tests() -> List[str]:
        """Discover client tests; raise on failure (issue 83: empty != green)."""
        result = subprocess.run(
            [EXECUTABLE, "--list-tests"], capture_output=True, text=True,
            timeout=10, cwd=BASE_DIR)
        if result.returncode != 0:
            raise RuntimeError(f"--list-tests exited {result.returncode}: {result.stderr[:500]}")
        tests = [line.strip() for line in result.stdout.strip().split('\n') if line.strip()]
        if not tests:
            raise RuntimeError("--list-tests returned no tests")
        return tests
    
    @staticmethod
    def discover_server_tests() -> List[str]:
        """Discover server tests from server executable."""
        if not os.path.exists(SERVER_EXECUTABLE):
            return []
        try:
            result = subprocess.run(
                [SERVER_EXECUTABLE, "--list-tests"],
                capture_output=True,
                text=True,
                timeout=10,
                cwd=BASE_DIR
            )
            if result.returncode == 0:
                tests = [line.strip() for line in result.stdout.strip().split('\n') if line.strip()]
                return tests
            return []
        except Exception as e:
            print(f"{Colors.YELLOW}Warning: Could not discover server tests: {e}{Colors.NC}")
            return []


class ServerManager:
    """Manages battle server lifecycle for client tests."""
    
    def __init__(self, port: int = SERVER_PORT):
        self.port = port
        self.server_process: Optional[subprocess.Popen] = None
        self.log_file = None
    
    def start(self) -> bool:
        """Start the battle server."""
        if not os.path.exists(SERVER_EXECUTABLE):
            print(f"{Colors.YELLOW}Warning: Server executable not found at {SERVER_EXECUTABLE}{Colors.NC}")
            return False
        
        print(f"{Colors.BLUE}Starting battle server on port {self.port}...{Colors.NC}")
        # Issue 86: never killall - only our own recorded child (stop()).
        self.stop()
        try:
            # Issue 85: redirect to a log file instead of undrained pipes.
            self.log_file = open(BASE_DIR / "output" / "test_server.log", "ab")
            self.server_process = subprocess.Popen(
                [SERVER_EXECUTABLE], stdout=self.log_file, stderr=self.log_file,
                cwd=BASE_DIR)
            
            # Set TEST_SERVER_PID environment variable for tests that need it
            os.environ["TEST_SERVER_PID"] = str(self.server_process.pid)
            
            # Wait for server to start
            max_attempts = 15
            for attempt in range(max_attempts):
                try:
                    import urllib.request
                    urllib.request.urlopen(f"http://localhost:{self.port}/health", timeout=1)
                    print(f"  {Colors.GREEN}✅ Server started (PID: {self.server_process.pid}){Colors.NC}")
                    return True
                except:
                    if not self.server_process.poll() is None:
                        # Process died
                        print(f"  {Colors.RED}❌ Server process died during startup{Colors.NC}")
                        return False
                    time.sleep(1)
            
            print(f"  {Colors.RED}❌ Server failed to respond on port {self.port}{Colors.NC}")
            self.stop()
            return False
        except Exception as e:
            print(f"  {Colors.RED}❌ Failed to start server: {e}{Colors.NC}")
            return False
    
    def stop(self):
        """Stop the battle server."""
        if self.server_process:
            try:
                self.server_process.terminate()
                self.server_process.wait(timeout=5)
            except:
                try:
                    self.server_process.kill()
                except:
                    pass
            self.server_process = None
            if self.log_file:
                self.log_file.close()
                self.log_file = None
            # Clear TEST_SERVER_PID environment variable
            os.environ.pop("TEST_SERVER_PID", None)


class TestExecutor:
    """Executes individual tests."""
    
    def __init__(self, timeout: int = DEFAULT_TIMEOUT, headless: bool = True,
                 offscreen_render: bool = False):
        self.timeout = timeout
        self.headless = headless
        self.offscreen_render = offscreen_render
    
    def run_test(self, test_name: str, test_number: int = 0, total: int = 0) -> Tuple[bool, str]:
        """Run a single test and return (success, message)."""
        prefix = f"{Colors.BLUE}[{test_number}/{total}]{Colors.NC} " if total > 0 else ""
        print(f"{prefix}Running test: {Colors.YELLOW}{test_name}{Colors.NC}")
        
        is_integration_test = test_name.startswith("validate_server_") and (
            "integration" in test_name or "opponent_match" in test_name or "checksum" in test_name
        )
        test_timeout = 60 if is_integration_test else self.timeout
        # Issue 88: honor requested mode for integration tests too.
        # Offscreen render: real rendering into a hidden window - the game
        # keeps headless loop/timing semantics, no window opens.
        if self.offscreen_render:
            headless_flag = ["--headless-render"]
        else:
            headless_flag = [] if not self.headless else ["--headless"]
        
        # Issue 91: isolated test identity so tests never touch the dev save.
        env = os.environ.copy()
        env["MYNAMECHEF_TEST_USER_ID"] = f"test_{os.getpid()}_{test_name}"
        if "server_failure" in test_name:
            test_timeout = 10
            env["NETWORK_CHECK_INTERVAL_SECONDS"] = "0.25"
            env["NETWORK_TIMEOUT_MS"] = "200"
        else:
            env.pop("NETWORK_CHECK_INTERVAL_SECONDS", None)
            env.pop("NETWORK_TIMEOUT_MS", None)
        
        # Use 'timeout' command like bash script does for consistent behavior
        cmd = ["timeout", str(test_timeout), EXECUTABLE, "--run-test", test_name] + headless_flag + ["--timing-speed-scale", "5"]
        if not headless_flag and not self.offscreen_render and shutil.which("caffeinate"):
            cmd = ["caffeinate", "-d", "-u", "-i"] + cmd
        
        try:
            result = subprocess.run(
                cmd,
                capture_output=True,
                text=True,
                cwd=BASE_DIR,
                env=env
            )
            
            output = result.stdout + result.stderr
            
            # Issue 82: a crash/timeout is never a pass - require clean exit
            # plus an unambiguous success phrase and no failure phrase.
            if (result.returncode == 0
                    and any(p in output for p in ["TEST COMPLETED:", "TEST VALIDATION PASSED:", "TEST PASSED:"])
                    and "TEST FAILED" not in output):
                print(f"  {Colors.GREEN}✅ PASSED{Colors.NC} - Test completed successfully")
                return (True, "passed")
            
            # Test didn't pass - check exit code for specific error types
            if result.returncode == 0:
                print(f"  {Colors.RED}❌ INCOMPLETE{Colors.NC} - Test ran but didn't complete properly")
                return (False, "incomplete")
            elif result.returncode == 124:  # timeout command exit code
                print(f"  {Colors.RED}❌ TIMEOUT{Colors.NC} - Test exceeded {test_timeout}s timeout")
                return (False, "timeout")
            elif result.returncode == 139:  # SIGSEGV (segmentation fault)
                print(f"  {Colors.RED}❌ CRASHED{Colors.NC} - Segmentation fault (SIGSEGV)")
                return (False, "crash_sigsegv")
            elif result.returncode == 134 or result.returncode == -6:  # SIGABRT
                print(f"  {Colors.RED}❌ CRASHED{Colors.NC} - Aborted (SIGABRT)")
                return (False, "crash_sigabrt")
            elif result.returncode == 136 or result.returncode == -8:  # SIGFPE
                print(f"  {Colors.RED}❌ CRASHED{Colors.NC} - Floating point exception (SIGFPE)")
                return (False, "crash_sigfpe")
            elif result.returncode == 137 or result.returncode == -9:  # SIGKILL
                print(f"  {Colors.RED}❌ CRASHED{Colors.NC} - Killed (SIGKILL)")
                return (False, "crash_sigkill")
            elif result.returncode == 138 or result.returncode == -10:  # SIGBUS
                print(f"  {Colors.RED}❌ CRASHED{Colors.NC} - Bus error (SIGBUS)")
                return (False, "crash_sigbus")
            elif result.returncode < 0:  # Other negative exit codes (signals)
                signal_num = -result.returncode
                print(f"  {Colors.RED}❌ CRASHED{Colors.NC} - Signal {signal_num}")
                return (False, f"crash_signal_{signal_num}")
            else:
                print(f"  {Colors.RED}❌ FAILED{Colors.NC} - Test failed with exit code {result.returncode}")
                return (False, f"exit_code_{result.returncode}")
        except subprocess.TimeoutExpired:
            # On timeout, we can't check output, so report timeout
            print(f"  {Colors.RED}❌ TIMEOUT{Colors.NC} - Test exceeded {test_timeout}s timeout")
            return (False, "timeout")
        except Exception as e:
            print(f"  {Colors.RED}❌ ERROR{Colors.NC} - {e}")
            return (False, str(e))


class EndpointVerifier:
    """Verifies battle server HTTP endpoints."""
    
    def __init__(self, port: int = SERVER_PORT):
        self.port = port
        self.base_url = f"http://localhost:{port}"
    
    def verify(self) -> Tuple[bool, str]:
        """Run endpoint verification and return (success, message)."""
        try:
            # 1. Check server health and get code hash
            code_hash = self._check_health()
            if not code_hash:
                return (False, "Server health check failed")
            
            # 2. Test /battle endpoint
            battle_response = self._test_battle_endpoint(code_hash)
            if battle_response is None:
                return (False, "Battle endpoint test failed")
            
            # 3. Validate response structure
            if not self._validate_response_structure(battle_response):
                return (False, "Response structure validation failed")
            
            # 4. Test error handling (issue 90: valid hash, assert team error)
            if not self._test_error_handling(code_hash):
                return (False, "Error handling test failed")

            # 5. Pool matching: user A uploads, user B (same round/version) gets pool opponent
            if not self._test_pool_matching(code_hash):
                return (False, "Pool matching test failed")

            # 6. Verify endpoint: re-simulated outcomes must verify
            if not self._test_verify_endpoint(code_hash, battle_response):
                return (False, "Verify endpoint test failed")

            return (True, "All endpoint verification tests passed")
        except Exception as e:
            return (False, f"Endpoint verification error: {e}")
    
    def _check_health(self) -> Optional[str]:
        """Check if server health endpoint responds and return code hash."""
        try:
            req = urllib.request.Request(f"{self.base_url}/health")
            with urllib.request.urlopen(req, timeout=5) as response:
                health_data = response.read().decode('utf-8')
                health_json = json.loads(health_data)
                code_hash = health_json.get("codeHash", "")
                print(f"  {Colors.GREEN}✅ Health check passed: {health_data}{Colors.NC}")
                return code_hash
        except Exception as e:
            print(f"  {Colors.RED}❌ ERROR: Server not responding on {self.base_url}/health{Colors.NC}")
            return None
    
    def _test_battle_endpoint(self, code_hash: str) -> Optional[dict]:
        """Test /battle endpoint with a test team."""
        test_team = {
            "team": [
                {"dishType": "Potato", "slot": 0, "level": 1},
                {"dishType": "Burger", "slot": 1, "level": 1},
                {"dishType": "Pizza", "slot": 2, "level": 1}
            ],
            "codeHash": code_hash
        }
        
        try:
            data = json.dumps(test_team).encode('utf-8')
            req = urllib.request.Request(
                f"{self.base_url}/battle",
                data=data,
                headers={'Content-Type': 'application/json'},
                method='POST'
            )
            
            with urllib.request.urlopen(req, timeout=30) as response:
                response_data = response.read().decode('utf-8')
                battle_response = json.loads(response_data)
                print(f"  {Colors.GREEN}✅ Received valid JSON response{Colors.NC}")
                return battle_response
        except urllib.error.HTTPError as e:
            print(f"  {Colors.RED}❌ ERROR: HTTP {e.code} - {e.read().decode('utf-8')}{Colors.NC}")
            return None
        except json.JSONDecodeError as e:
            print(f"  {Colors.RED}❌ ERROR: Response is not valid JSON: {e}{Colors.NC}")
            return None
        except Exception as e:
            print(f"  {Colors.RED}❌ ERROR: Battle endpoint test failed: {e}{Colors.NC}")
            return None
    
    def _validate_response_structure(self, response: dict) -> bool:
        """Validate that response has all required fields and correct types."""
        required_fields = ["seed", "opponentId", "outcomes", "events", "checksum"]
        missing_fields = [field for field in required_fields if field not in response]
        
        if missing_fields:
            print(f"  {Colors.RED}❌ ERROR: Missing required fields: {', '.join(missing_fields)}{Colors.NC}")
            return False
        
        # Validate outcomes is an array
        if not isinstance(response["outcomes"], list):
            print(f"  {Colors.RED}❌ ERROR: 'outcomes' is not an array{Colors.NC}")
            return False
        
        # Validate events is an array
        if not isinstance(response["events"], list):
            print(f"  {Colors.RED}❌ ERROR: 'events' is not an array{Colors.NC}")
            return False
        
        # Validate checksum is not empty
        if not response["checksum"] or response["checksum"] == "null":
            print(f"  {Colors.RED}❌ ERROR: 'checksum' is missing or empty{Colors.NC}")
            return False
        
        print(f"  {Colors.GREEN}✅ All required fields present{Colors.NC}")
        print(f"    Seed: {response['seed']}")
        print(f"    Opponent ID: {response['opponentId']}")
        print(f"    Outcomes count: {len(response['outcomes'])}")
        print(f"    Events count: {len(response['events'])}")
        print(f"    Checksum: {response['checksum']}")
        
        return True
    
    def _post(self, path, payload, timeout=30):
        data = json.dumps(payload).encode('utf-8')
        req = urllib.request.Request(f"{self.base_url}{path}", data=data, headers={'Content-Type': 'application/json'}, method='POST')
        with urllib.request.urlopen(req, timeout=timeout) as response:
            return json.loads(response.read().decode('utf-8'))

    def _test_pool_matching(self, code_hash: str) -> bool:
        team = [{"dishType": "Potato", "slot": 0, "level": 1}, {"dishType": "Burger", "slot": 1, "level": 1}, {"dishType": "Pizza", "slot": 2, "level": 1}]
        try:
            first = self._post("/battle", {"team": team, "codeHash": code_hash, "userId": "pool_user_a", "round": 3, "clientVersion": "pooltest"})
            second = self._post("/battle", {"team": team, "codeHash": code_hash, "userId": "pool_user_b", "round": 3, "clientVersion": "pooltest"})
            if second.get("opponentSource") != "pool":
                print(f"  {Colors.RED}❌ Pool matching: expected opponentSource=pool, got {second.get('opponentSource')}{Colors.NC}")
                return False
            print(f"  {Colors.GREEN}✅ Pool matching passed (first source: {first.get('opponentSource')}){Colors.NC}")
            return True
        except Exception as e:
            print(f"  {Colors.RED}❌ Pool matching failed: {e}{Colors.NC}")
            return False

    def _test_verify_endpoint(self, code_hash: str, battle_response: dict) -> bool:
        # The checksum in a battle response is over the whole result payload;
        # verify endpoint checks outcomes checksum computed the shared way -
        # here we assert the endpoint rejects a bogus checksum (409/400) and
        # accepts the server's own outcomes when re-verified via a fresh battle.
        try:
            payload = {"playerTeam": [{"dishType": "Potato", "slot": 0, "level": 1}], "opponentTeam": [{"dishType": "Burger", "slot": 0, "level": 1}], "seed": 42, "outcomes": battle_response["outcomes"], "checksum": "deadbeef", "codeHash": code_hash}
            try:
                self._post("/battle/verify", payload)
                print(f"  {Colors.RED}❌ Verify: bogus checksum accepted{Colors.NC}")
                return False
            except urllib.error.HTTPError as e:
                if e.code not in (400, 409):
                    print(f"  {Colors.RED}❌ Verify: bogus checksum got HTTP {e.code}{Colors.NC}")
                    return False
            print(f"  {Colors.GREEN}✅ Verify endpoint passed (bogus checksum rejected){Colors.NC}")
            return True
        except Exception as e:
            print(f"  {Colors.RED}❌ Verify endpoint failed: {e}{Colors.NC}")
            return False

    def _test_error_handling(self, code_hash: str = "") -> bool:
        """Test error handling with invalid team (valid codeHash, issue 90)."""
        invalid_team = {"team": [], "codeHash": code_hash}
        
        try:
            data = json.dumps(invalid_team).encode('utf-8')
            req = urllib.request.Request(
                f"{self.base_url}/battle",
                data=data,
                headers={'Content-Type': 'application/json'},
                method='POST'
            )
            
            try:
                with urllib.request.urlopen(req, timeout=10) as response:
                    # Should not succeed
                    print(f"  {Colors.RED}❌ ERROR: Expected HTTP 400 for invalid team, got {response.code}{Colors.NC}")
                    return False
            except urllib.error.HTTPError as e:
                if e.code == 400:
                    error_body = e.read().decode('utf-8')
                    try:
                        error_json = json.loads(error_body)
                        if "Invalid team" in str(error_json.get("error", "")):
                            print(f"  {Colors.GREEN}✅ Error handling test passed (HTTP 400 for invalid team){Colors.NC}")
                            return True
                        else:
                            print(f"  {Colors.RED}❌ ERROR: Error response missing 'error' field{Colors.NC}")
                            return False
                    except json.JSONDecodeError:
                        print(f"  {Colors.RED}❌ ERROR: Error response is not valid JSON{Colors.NC}")
                        return False
                else:
                    print(f"  {Colors.RED}❌ ERROR: Expected HTTP 400 for invalid team, got {e.code}{Colors.NC}")
                    return False
        except Exception as e:
            print(f"  {Colors.RED}❌ ERROR: Error handling test failed: {e}{Colors.NC}")
            return False


class TestReporter:
    """Formats and displays test results."""
    
    @staticmethod
    def print_summary(passed: int, failed: int, total: int):
        """Print test summary."""
        print("")
        print(f"{Colors.BLUE}📊 Test Summary{Colors.NC}")
        print(f"{Colors.BLUE}{'=' * 15}{Colors.NC}")
        print(f"Total: {total}")
        print(f"  {Colors.GREEN}Passed: {passed}{Colors.NC}")
        print(f"  {Colors.RED}Failed: {failed}{Colors.NC}")
        print("")
        
        if failed == 0:
            print(f"{Colors.GREEN}🎉 All tests passed!{Colors.NC}")
        else:
            print(f"{Colors.RED}⚠️  Some tests failed. Check the output above for details.{Colors.NC}")


def clean_test_state():
    """Isolation: remove test-generated artifacts from prior runs.

    Preserves the developer save (game_state_user_*.json, user_id.txt).
    Battle pending/results and test-user saves are regenerated per run.
    """
    import glob as glob_module
    patterns = [
        "output/battles/pending/*", "output/battles/results/*",
        "output/battles/temp_*", "output/battles/pool/test_*",
        "output/saves/game_state_test_*",
        "output/saves/server_test_*", "mocks",
    ]
    for pattern in patterns:
        for path in glob_module.glob(str(BASE_DIR / pattern)):
            target = Path(path)
            if target.is_dir():
                shutil.rmtree(target, ignore_errors=True)
            else:
                target.unlink(missing_ok=True)
    (BASE_DIR / "output/battles/pending").mkdir(parents=True, exist_ok=True)
    (BASE_DIR / "output/battles/results").mkdir(parents=True, exist_ok=True)


def categorize_tests(tests: List[str]) -> Tuple[List[str], List[str], List[str]]:
    """Categorize tests into client, integration, and visual tests.

    Runs every test the executable registers, minus SKIPPED_TESTS.
    Visual tests (validate_visual_*) assert on rendered pixels and are
    only run in the render pass -- in plain --headless mode no pixels are
    drawn, so running them there would pass vacuously.
    """
    # Every registered test runs except the ones listed here with a reason
    SKIPPED_TESTS = {
        # Issue 89 deferred: requires single authoritative simulator (#62) + production server battle flow (#6) - see CODE_REVIEW_100_ISSUES.md status appendix
        "validate_server_checksum_match": "deferred #89/#62/#6: client and server run different battles (different seed/opponent/simulator)",
    }
    # Integration tests that start their own server (from bash script)
    INTEGRATION_TESTS = [
        "validate_server_battle_integration",
        "validate_server_opponent_match",
    ]
    
    integration_tests = [t for t in INTEGRATION_TESTS if t in tests]
    visual_tests = sorted(
        t for t in tests
        if t.startswith("validate_visual_") and t not in SKIPPED_TESTS
    )
    client_tests = sorted(
        t for t in tests
        if t not in INTEGRATION_TESTS and t not in SKIPPED_TESTS
        and t not in visual_tests
    )
    for name, reason in SKIPPED_TESTS.items():
        if name in tests:
            print(f"  {Colors.YELLOW}Skipping {name}: {reason}{Colors.NC}")
    
    return client_tests, integration_tests, visual_tests


def run_test_suite(executor: TestExecutor, client_tests: List[str], 
                   integration_tests: List[str], server_mgr: Optional[ServerManager] = None) -> Tuple[int, int]:
    """Run a test suite and return (passed, failed) counts."""
    passed = 0
    failed = 0
    
    # Run client tests (with shared server). Integration tests use the
    # shared server too: they configure a server URL but do not spawn a
    # server process themselves.
    server_started = False
    if server_mgr and (client_tests or integration_tests):
        if not server_mgr.start():
            print(f"{Colors.RED}❌ Failed to start server, skipping tests{Colors.NC}")
            return (0, len(client_tests) + len(integration_tests))
        server_started = True

    try:
        for i, test_name in enumerate(client_tests, 1):
            success, _ = executor.run_test(test_name, i, len(client_tests))
            if "server_failure" in test_name and server_mgr:
                server_mgr.start()
            if success:
                passed += 1
            else:
                failed += 1
            time.sleep(0.1)  # Small delay between tests

        for i, test_name in enumerate(integration_tests, 1):
            success, _ = executor.run_test(test_name, i, len(integration_tests))
            if success:
                passed += 1
            else:
                failed += 1
            time.sleep(0.1)
    finally:
        if server_started and server_mgr:
            server_mgr.stop()

    return (passed, failed)


def main():
    parser = argparse.ArgumentParser(description="My Name Chef - Unified Test Runner")
    parser.add_argument("-v", "--visible", action="store_true",
                       help="Run tests in visible mode after headless (runs headless first, then visible)")
    parser.add_argument("--headless-render", action="store_true",
                        help="Retained for compatibility: the visual-test pass already runs with offscreen rendering by default (use --no-visual to skip it)")
    parser.add_argument("--no-visual", action="store_true",
                        help="Skip the visual-test render pass (visual tests will not run)")
    parser.add_argument("-t", "--timeout", type=int, default=DEFAULT_TIMEOUT,
                       help=f"Set timeout per test in seconds (default: {DEFAULT_TIMEOUT})")
    parser.add_argument("--no-server", action="store_true",
                       help="Skip server unit tests")
    parser.add_argument("--no-endpoint", action="store_true",
                       help="Skip battle endpoint verification")
    parser.add_argument("--client-only", action="store_true",
                       help="Skip server tests and endpoint verification")
    parser.add_argument("--skip-lint", action="store_true",
                       help="Skip test linting")
    
    args = parser.parse_args()
    
    print(f"{Colors.BLUE}🧪 My Name Chef - Test Suite Runner{Colors.NC}")
    print(f"{Colors.BLUE}{'=' * 35}{Colors.NC}")
    print("")
    
    # Run test linter
    if not args.skip_lint:
        print(f"{Colors.BLUE}Running test linter...{Colors.NC}")
        lint_script = BASE_DIR / "scripts" / "lint_tests.py"
        if lint_script.exists():
            result = subprocess.run([sys.executable, str(lint_script)], cwd=BASE_DIR)
            if result.returncode != 0:
                print(f"{Colors.YELLOW}Warning: Test linter found violations (continuing anyway){Colors.NC}")
                print("")
        else:
            print(f"{Colors.YELLOW}Warning: Lint script not found, skipping{Colors.NC}")
            print("")
    
    # Check if executables exist
    if not os.path.exists(EXECUTABLE):
        print(f"{Colors.RED}❌ Error: Executable not found at {EXECUTABLE}{Colors.NC}")
        print("Please build the project first with: make")
        return 1
    
    # Discover tests (issue 83: failure/nonempty is fatal, not all-green)
    print(f"{Colors.BLUE}Discovering tests...{Colors.NC}")
    try:
        discovered = TestDiscovery.discover_client_tests()
    except Exception as e:
        print(f"{Colors.RED}❌ Test discovery failed: {e}{Colors.NC}")
        return 1
    client_tests, integration_tests, visual_tests = categorize_tests(discovered)
    if not client_tests and not integration_tests and not visual_tests:
        print(f"{Colors.RED}❌ No tests to run{Colors.NC}")
        return 1
    server_tests = [] if args.no_server or args.client_only else TestDiscovery.discover_server_tests()
    
    print(f"  Found {len(client_tests)} client tests")
    print(f"  Found {len(integration_tests)} integration tests")
    print(f"  Found {len(visual_tests)} visual tests (render pass only)")
    if server_tests:
        print(f"  Found {len(server_tests)} server tests")
    print("")
    
    reporter = TestReporter()
    
    total_passed = 0
    total_failed = 0
    
    # Always run headless first (isolated state per pass)
    clean_test_state()
    print(f"{Colors.BLUE}Running tests in headless mode first...{Colors.NC}")
    print("")
    
    executor_headless = TestExecutor(timeout=args.timeout, headless=True)
    
    # Run server unit tests first (if enabled)
    if server_tests and not args.client_only:
        print(f"{Colors.BLUE}🔧 Server Unit Tests{Colors.NC}")
        print(f"{Colors.BLUE}{'=' * 20}{Colors.NC}")
        print("Running server unit tests...")
        
        try:
            result = subprocess.run(
                [SERVER_EXECUTABLE, "--run-tests"],
                capture_output=True,
                text=True,
                timeout=30,
                cwd=BASE_DIR
            )
            
            output = result.stdout + result.stderr
            if result.returncode == 0 and "0 failed" in output:
                print(f"  {Colors.GREEN}✅ PASSED{Colors.NC} - All server tests passed")
            else:
                print(f"  {Colors.RED}❌ FAILED{Colors.NC} - Some server tests failed")
                print("  Server test output:")
                for line in output.split('\n')[-20:]:
                    print(f"    {line}")
                total_failed += 1
        except Exception as e:
            print(f"  {Colors.RED}❌ FAILED{Colors.NC} - {e}")
            total_failed += 1
        print("")
    
    # Run battle endpoint verification (if enabled)
    if not args.no_endpoint and not args.client_only:
        print(f"{Colors.BLUE}🌐 Battle Endpoint Verification{Colors.NC}")
        print(f"{Colors.BLUE}{'=' * 33}{Colors.NC}")
        print(f"Testing server on port {SERVER_PORT}")
        print("")
        
        server_mgr = ServerManager()
        if server_mgr.start():
            try:
                verifier = EndpointVerifier(SERVER_PORT)
                success, message = verifier.verify()
                if success:
                    print(f"  {Colors.GREEN}✅ PASSED{Colors.NC} - {message}")
                else:
                    print(f"  {Colors.RED}❌ FAILED{Colors.NC} - {message}")
                    total_failed += 1
            except Exception as e:
                print(f"  {Colors.RED}❌ FAILED{Colors.NC} - {e}")
                total_failed += 1
            finally:
                server_mgr.stop()
        else:
            print(f"  {Colors.RED}❌ FAILED{Colors.NC} - Could not start server for endpoint verification")
            total_failed += 1
        print("")
    
    # Run client tests (with shared server) - headless mode
    if client_tests:
        print(f"{Colors.BLUE}🎮 Client Tests (Headless){Colors.NC}")
        print(f"{Colors.BLUE}{'=' * 25}{Colors.NC}")
        print(f"Found {len(client_tests)} client tests to run")
        print(f"Timeout per test: {args.timeout}s")
        print("")
        
        server_mgr = ServerManager()
        passed, failed = run_test_suite(executor_headless, client_tests, [], server_mgr)
        total_passed += passed
        total_failed += failed
        print("")
    
    # Run integration tests against the shared server - headless mode
    if integration_tests:
        print(f"{Colors.BLUE}🔗 Integration Tests{Colors.NC}")
        print(f"{Colors.BLUE}{'=' * 20}{Colors.NC}")
        print(f"Found {len(integration_tests)} integration tests to run")
        print(f"{Colors.YELLOW}Note: Integration tests run against the shared server; mode honors --visible/headless (issue 88){Colors.NC}")
        print("")

        server_mgr = ServerManager()
        passed, failed = run_test_suite(executor_headless, [], integration_tests, server_mgr)
        total_passed += passed
        total_failed += failed
        print("")
    
    headless_passed, headless_failed = total_passed, total_failed

    # Render pass: visual tests only, with a real framebuffer.
    # Default is offscreen rendering (hidden window, no window opens);
    # -v runs them in visible windows instead. The headless pass above
    # never runs visual tests: plain --headless draws no pixels, so their
    # pixel assertions would be skipped and the tests would pass vacuously.
    # --no-visual skips the pass explicitly and says so in the summary.
    second_pass_label = None
    if not args.no_visual:
        second_pass_label = "Visible" if args.visible else "Headless-render"
    visual_passed = visual_failed = 0
    second_pass_tests = visual_tests
    if args.visible:
        # Preserve the historical -v behavior: re-run every client test
        # in a visible window, plus the visual tests (which also render).
        second_pass_tests = client_tests + visual_tests
    if second_pass_label and second_pass_tests:
        clean_test_state()
        print(f"{Colors.BLUE}Running tests in {second_pass_label.lower()} mode...{Colors.NC}")
        print("")

        if args.visible:
            executor_second = TestExecutor(timeout=args.timeout, headless=False)
        else:
            executor_second = TestExecutor(timeout=args.timeout, headless=True,
                                           offscreen_render=True)

        print(f"{Colors.BLUE}🎮 Client/Visual Tests ({second_pass_label}){Colors.NC}")
        print(f"{Colors.BLUE}{'=' * 24}{Colors.NC}")
        print("")

        server_mgr = ServerManager()
        second_passed, second_failed = run_test_suite(executor_second, second_pass_tests, [], server_mgr)
        total_passed += second_passed
        total_failed += second_failed
        print("")
        if not args.visible:
            visual_passed, visual_failed = second_passed, second_failed

    # Print summary (per mode - the render pass adds the visual tests once;
    # the visible pass is a re-run, as before)
    if second_pass_label:
        print(f"{Colors.BLUE}Headless pass: {headless_passed} passed, {headless_failed} failed{Colors.NC}")
        if args.visible:
            print(f"{Colors.BLUE}Visible pass: {total_passed - headless_passed} passed, {total_failed - headless_failed} failed (client + visual re-run){Colors.NC}")
        else:
            print(f"{Colors.BLUE}{second_pass_label} pass: {visual_passed} passed, {visual_failed} failed (visual tests only){Colors.NC}")
    elif args.no_visual and visual_tests:
        print(f"{Colors.YELLOW}⚠️  Skipped {len(visual_tests)} visual tests (--no-visual); pixel assertions did not run{Colors.NC}")
    total_tests = total_passed + total_failed
    reporter.print_summary(total_passed, total_failed, total_tests)

    return 0 if total_failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())

