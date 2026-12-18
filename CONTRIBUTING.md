# Contributing to EQIVA EQ3 HomeKit

Development for the EQ3 firmware takes place in `dlbogdan/eqiva-eq3-homekit`.

> [!NOTE]
>
> AI/LLM Guidelines
>
> Use of LLMs is permitted to produce the code or content for the wiki as long as the following rules are followed:
>
> - Ensure no unnecessary information is added
> - Ensure no unnecessary dependencies are added
> - Ensure the PR does not include changes to unrelated files and/or unrelated changes within the same file, keep it focused on the purpose of the PR
>
> All of the above implies of course human review, and in short, this is about using the tools at your disposal to assist you, not the other way around,
> "AI Slop" will not be tolerated.
>
> If you cannot follow this, you're still welcomed to open an issue with your suggestions, but again, try to not over-rely
> on AI since it could hallucinate stuff and only makes it harder for everyone else to understand the issue, use your own words as much as you can to
> explain what needs fixing or what should be added.

## How to Contribute

### Getting Started

Clone the project locally. Git must have access to the private
`dlbogdan/HomeSpan` submodule as well as this repository.
   ```bash
   git clone --recurse-submodules https://github.com/dlbogdan/eqiva-eq3-homekit.git
   cd eqiva-eq3-homekit
   ```

### Development Setup

1. **Install ESP-IDF 5.5.6** (see the [ESP-IDF Installation Guide](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/get-started/index.html#what-you-need) for details):

2. **Install web development dependencies**:
   ```bash
   cd data
   bun install --frozen-lockfile
   ```

3. **Update submodules**:
   ```bash
   git submodule update --init --recursive
   ```

### Making Changes

1. **Create a feature branch**:
   ```bash
   git checkout -b feature/your-feature-name
   ```

2. **Make your changes** following our coding standards (see below)

3. **Test your changes**:
   - For ESP32 firmware: `idf.py build && idf.py flash monitor`
   - For the web interface: `cd data && bun run dev`
   - Host suites (no board needed): `cmake -S test/host -B build-host && cmake --build build-host && ctest --test-dir build-host --output-on-failure` (configure with `-DEQIVA_HOST_TSAN=ON` to build the TSan targets; run those with `setarch "$(uname -m)" -R ctest --test-dir build-host -R _tsan_ --output-on-failure` on kernels where TSan needs ASLR disabled)
   - DDK host tests: `cmake -S components/DigitalDoorKey/tests -B build-ddk -DCMAKE_BUILD_TYPE=Release && cmake --build build-ddk --parallel && ctest --test-dir build-ddk --output-on-failure -E '^aliro_ble_flow_test$'` (the excluded test has a pre-existing timing-sensitive failure noted in `UPSTREAM_PR_DRAFTS.md`; CI runs the same subset)
   - Web checks: `cd data && bun install --frozen-lockfile && cd .. && ./scripts/check-web-eq3.sh`

   CI runs the host, DDK host and web suites on every PR (`host-checks` in
   `.github/workflows/host-checks.yml`, called from `pr.yml`/`esp32.yml`); these jobs,
   the firmware build matrix and the LittleFS build are required checks before merge.

4. **Commit your changes**:
   ```bash
   git add .
   git commit -m "feat: add your feature description"
   ```

5. **Push to your fork**:
   ```bash
   git push origin feature/your-feature-name
   ```

6. **Create a Pull Request** on GitHub

### Pull Request Process

1. Title your PR with a clear and descriptive title
2. Provide a detailed description of your changes and the problem you're trying to solve
3. **Request review** from maintainers
4. **Address review feedback** promptly
5. **Squash commits** if requested

## Types of Contributions

### Bug Reports

- Include steps to reproduce
- Provide system information
- Include relevant logs and/or screenshots

### Feature Requests

- Explain the use case
- Describe the expected behavior
- Consider implementation complexity

### Code Contributions

- **Firmware**: ESP32 C++ code in `main/`
- **Web Interface**: Svelte code in `data/`
- **Documentation**: Markdown files in `docs/content`

### Documentation

- Fix typos and improve clarity
- Add missing documentation
- Update outdated information

### Testing

- Test on different hardware configurations
- Report compatibility issues
- Validate new features
- Performance benchmarking

## Coding Standards

### C++ Code (ESP32 Firmware)

```cpp
// Use consistent indentation (2 spaces)
// Use meaningful variable names
// Add comments for complex logic

class ExampleClass {
public:
  void exampleMethod();
  
private:
  int m_exampleVariable;
};
```

### Commit Messages

Follow [Conventional Commits](https://www.conventionalcommits.org/):

```
<type>(<scope>): <description>

[optional body]

[optional footer]
```

Types:
- `feat`: New feature
- `fix`: Bug fix
- `docs`: Documentation changes
- `style`: Code style changes
- `refactor`: Code refactoring
- `test`: Test changes
- `chore`: Maintenance tasks

Examples:
```
feat(nfc): add support for multiple card types
fix(web): resolve configuration save issue
docs: update installation guide for Windows
```

## Testing Guidelines

### Hardware Compatibility

Test on different ESP32 variants:
- ESP32-WROOM-32
- ESP32-S3
- ESP32-C3
- ESP32-C6

## Security Guidelines

### Code Security

- Validate all inputs
- Use secure random number generation
- Implement proper error handling
- Avoid hardcoded secrets

### Cryptographic Operations

- Use established libraries
- Follow cryptographic best practices
- Secure key storage (not implemented atm)
- Proper random seeding

### Network Security

- Validate certificates
- Implement proper authentication
- Avoid information leakage

## Getting Help

### Before Asking

1. Check existing issues and discussions
2. Read the documentation thoroughly
3. Search closed issues for similar problems
4. Test with the latest development version

### How to Ask

1. Use the appropriate template
2. Provide complete information
3. Include relevant logs and screenshots
4. Be specific about your environment
5. Describe what you've already tried

### Community Resources

- **Discord**: [Join our server](https://discord.com/invite/VWpZ5YyUcm)
- **GitHub Discussions**: For general questions and ideas
- **GitHub Issues**: For bug reports and feature requests
- **Documentation**: [Read the docs](docs/content/_index.md)

## Recognition

Contributors will be:
- **Given credit** in release notes
- **Invited to the contributors team** after significant contributions

## 📜 Legal

### License

By contributing, you agree that your contributions will be licensed under the same MIT License that covers the project.

### Copyright

You retain copyright to your contributions. We ask that you license them under the MIT license so they can be included in the main project.

---

Thank you for contributing to EQIVA EQ3 HomeKit.
